// Host tests for `espidfcpp::HttpClient`.
//
// A scripted POSIX server on the loopback interface answers each connection
// with the next fixed response. The cases prove the wrapper reports the
// transport outcome and the captured body without interpreting either, so no
// TLS or internet is needed.
#include "espidfcpp/http_client.hpp"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>
#include <variant>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "unity.h"
#include "utility/static_string.hpp"
#include "utility/static_vector.hpp"
#include "utility/to_string.hpp"

namespace {

using thermo::espidfcpp::HttpClient;
using thermo::espidfcpp::HttpClientResponse;
using thermo::espidfcpp::HttpStatusError;
using thermo::espidfcpp::HttpTransportError;
using thermo::utility::static_string;
using thermo::utility::static_vector;

constexpr std::size_t kMaxScriptedResponses = 4;
constexpr std::size_t kMaxResponseBytes = 512;
constexpr std::size_t kMaxRequestBytes = 1024;

using ScriptedResponse = static_string<kMaxResponseBytes>;
using ScriptedResponses =
    static_vector<ScriptedResponse, kMaxScriptedResponses>;
using ReceivedRequest = static_string<kMaxRequestBytes>;
using ReceivedRequests = static_vector<ReceivedRequest, kMaxScriptedResponses>;

static_string<64> make_url(std::uint16_t port, char const* path)
{
    static_string<64> url{"http://127.0.0.1:"};
    thermo::utility::append_uint(url, port);
    url += path;
    return url;
}

ScriptedResponse with_port(ScriptedResponse const& text, std::uint16_t port)
{
    constexpr std::string_view kPortToken{"{port}"};
    std::string_view const view{text.data(), text.size()};
    ScriptedResponse out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t const at = view.find(kPortToken, pos);
        if (at == std::string_view::npos) {
            out.append(view.data() + pos, view.size() - pos);
            return out;
        }
        out.append(view.data() + pos, at - pos);
        thermo::utility::append_uint(out, port);
        pos = at + kPortToken.size();
    }
}

bool starts_with(ReceivedRequest const& text, std::string_view prefix)
{
    return std::string_view{text.data(), text.size()}.starts_with(prefix);
}

void assert_body(HttpClientResponse const& response, std::string_view expected)
{
    TEST_ASSERT_EQUAL_UINT(expected.size(), response.body.size());
    TEST_ASSERT_EQUAL_CHAR_ARRAY(expected.data(), response.body.data(),
                                 expected.size());
}

// The FreeRTOS linux port ticks from SIGALRM without SA_RESTART, so a signal
// arriving during a POSIX socket call makes it fail with EINTR.
template<typename Operation>
auto retry_eintr(Operation operation) -> decltype(operation())
{
    for (;;) {
        auto const result = operation();
        if (result >= 0 || errno != EINTR) {
            return result;
        }
    }
}

// Accepts one connection per scripted response, reads whatever the client
// sends, writes that response, and closes. `{port}` in a response is replaced
// with the server's port so a redirect can point back at it. The destructor
// unblocks accept() before joining.
class ScriptedServer {
  public:
    explicit ScriptedServer(ScriptedResponse response)
        : ScriptedServer(ScriptedResponses{response})
    {
    }

    explicit ScriptedServer(ScriptedResponses responses) : responses_(responses)
    {
        listener_ =
            retry_eintr([this]() { return ::socket(AF_INET, SOCK_STREAM, 0); });
        if (listener_ < 0) {
            TEST_FAIL_MESSAGE("socket() failed");
            std::abort();
        }

        int reuse = 1;
        (void)retry_eintr([this, &reuse]() {
            return ::setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &reuse,
                                sizeof(reuse));
        });

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        TEST_ASSERT_EQUAL(
            0, retry_eintr([&]() {
                return ::bind(listener_, reinterpret_cast<sockaddr*>(&address),
                              sizeof(address));
            }));

        socklen_t length = sizeof(address);
        TEST_ASSERT_EQUAL(
            0, retry_eintr([&]() {
                return ::getsockname(
                    listener_, reinterpret_cast<sockaddr*>(&address), &length);
            }));
        port_ = ntohs(address.sin_port);
        for (ScriptedResponse& response : responses_) {
            response = with_port(response, port_);
        }
        int const backlog =
            responses_.empty() ? 1 : static_cast<int>(responses_.size());
        TEST_ASSERT_EQUAL(0, retry_eintr([this, backlog]() {
                              return ::listen(listener_, backlog);
                          }));
        worker_ = std::thread([this]() { serve(); });
    }

    ScriptedServer(ScriptedServer const&) = delete;
    ScriptedServer& operator=(ScriptedServer const&) = delete;
    ScriptedServer(ScriptedServer&&) = delete;
    ScriptedServer& operator=(ScriptedServer&&) = delete;

    ~ScriptedServer()
    {
        (void)retry_eintr(
            [this]() { return ::shutdown(listener_, SHUT_RDWR); });
        if (worker_.joinable()) {
            worker_.join();
        }
        ::close(listener_);
    }

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

    // The complete request the worker received: request line, headers, and
    // body. Synchronises with the worker, so it is safe after the response has
    // been delivered.
    [[nodiscard]] ReceivedRequest request() const
    {
        std::lock_guard<std::mutex> const lock(mutex_);
        return requests_.empty() ? ReceivedRequest{} : requests_[0];
    }

    [[nodiscard]] ReceivedRequests requests() const
    {
        std::lock_guard<std::mutex> const lock(mutex_);
        return requests_;
    }

  private:
    void serve() noexcept
    {
        for (ScriptedResponse const& scripted : responses_) {
            int const client = retry_eintr(
                [this]() { return ::accept(listener_, nullptr, nullptr); });
            if (client < 0) {
                return;
            }

            ReceivedRequest request;
            char buffer[512];
            for (;;) {
                std::string_view const view{request.data(), request.size()};
                std::size_t const header_end = view.find("\r\n\r\n");
                if (header_end != std::string_view::npos) {
                    std::size_t body_length = 0;
                    std::size_t const length_at = view.find("Content-Length:");
                    if (length_at != std::string_view::npos &&
                        length_at < header_end) {
                        body_length =
                            std::strtoul(request.c_str() + length_at +
                                             std::strlen("Content-Length:"),
                                         nullptr, 10);
                    }
                    if (request.size() >= header_end + 4 + body_length) {
                        break;
                    }
                }
                ssize_t const received = retry_eintr(
                    [&]() { return ::read(client, buffer, sizeof(buffer)); });
                if (received <= 0) {
                    break;
                }
                request.append(buffer, static_cast<std::size_t>(received));
            }

            {
                std::lock_guard<std::mutex> const lock(mutex_);
                requests_.push_back(request);
            }
            (void)retry_eintr([&]() {
                return ::write(client, scripted.data(), scripted.size());
            });
            ::close(client);
        }
    }

    int listener_{-1};
    std::uint16_t port_{0};
    ScriptedResponses responses_;
    mutable std::mutex mutex_;
    ReceivedRequests requests_;
    std::thread worker_;
};

}  // namespace

TEST_CASE("http client: a 200 response is a value with its body",
          "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Content-Length: 11\r\n"
        "Connection: close\r\n\r\n"
        R"({"ok":true})");
    HttpClient client;
    const auto url = make_url(server.port(), "/probe");

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    TEST_ASSERT_FALSE(result->body_truncated);
    assert_body(*result, R"({"ok":true})");
}

TEST_CASE("http client: a 200 HTML body is a value, not a judgement",
          "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
        "Content-Length: 14\r\n"
        "Connection: close\r\n\r\n"
        "<h1>error</h1>");
    HttpClient client;
    const auto url = make_url(server.port(), "/probe");

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, "<h1>error</h1>");
}

TEST_CASE("http client: a 404 is a status error", "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n"
        "Connection: close\r\n\r\nnot found");
    HttpClient client;
    const auto url = make_url(server.port(), "/probe");

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpStatusError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_EQUAL_INT(404, error->response.http_status);
    assert_body(error->response, "not found");
}

TEST_CASE("http client: a 500 is a status error", "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n"
        "Connection: close\r\n\r\n");
    HttpClient client;
    const auto url = make_url(server.port(), "/probe");

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpStatusError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_EQUAL_INT(500, error->response.http_status);
}

TEST_CASE("http client: an empty URL is a transport error", "[http_client]")
{
    HttpClient client;
    const auto result = client.probe("");
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpTransportError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, error->error);
    TEST_ASSERT_EQUAL_INT(0, error->response.http_status);
}

TEST_CASE("http client: a GET that cannot connect is a transport error",
          "[http_client]")
{
    HttpClient client;

    const auto result =
        client.probe("http://127.0.0.1:1/probe", std::chrono::seconds{5});
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpTransportError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, error->error);
    TEST_ASSERT_EQUAL_INT(0, error->response.http_status);
}

TEST_CASE("http client: a body past the capacity is truncated", "[http_client]")
{
    static_string<300> long_body;
    for (std::size_t index = 0; index < long_body.capacity(); ++index) {
        long_body.push_back('x');
    }
    ScriptedResponse response{
        "HTTP/1.1 200 OK\r\nContent-Length: 300\r\n"
        "Connection: close\r\n\r\n"};
    response.append(long_body.data(), long_body.size());
    ScriptedServer const server(response);
    HttpClient client;
    const auto url = make_url(server.port(), "/probe");

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    TEST_ASSERT_TRUE(result->body_truncated);
    TEST_ASSERT_EQUAL_UINT(thermo::espidfcpp::kHttpClientResponseBodyCapacity,
                           result->body.size());
    TEST_ASSERT_EQUAL_CHAR_ARRAY(
        long_body.data(), result->body.data(),
        thermo::espidfcpp::kHttpClientResponseBodyCapacity);
}

TEST_CASE("http client: a POST reports its 200 body and sends the request",
          "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Content-Length: 11\r\n"
        "Connection: close\r\n\r\n"
        R"({"ok":true})");
    HttpClient client;
    const auto url = make_url(server.port(), "/post");
    char const body[] = R"({"samples":[]})";

    const auto result = client.post(url.c_str(), body, sizeof(body) - 1,
                                    std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, R"({"ok":true})");

    const auto request = server.request();
    TEST_ASSERT_TRUE(starts_with(request, "POST "));
    TEST_ASSERT_NOT_NULL(strstr(request.c_str(), body));
}

TEST_CASE("http client: a POST 200 HTML body is a value", "[http_client]")
{
    ScriptedServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
        "Content-Length: 14\r\n"
        "Connection: close\r\n\r\n"
        "<h1>error</h1>");
    HttpClient client;
    const auto url = make_url(server.port(), "/post");
    char const body[] = R"({"samples":[]})";

    const auto result = client.post(url.c_str(), body, sizeof(body) - 1,
                                    std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, "<h1>error</h1>");
}

TEST_CASE("http client: a POST that cannot connect is a transport error",
          "[http_client]")
{
    HttpClient client;
    char const body[] = R"({"samples":[]})";

    const auto result = client.post("http://127.0.0.1:1/post", body,
                                    sizeof(body) - 1, std::chrono::seconds{5});
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpTransportError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, error->error);
}

TEST_CASE("http client: a POST follows a 302 redirect with GET",
          "[http_client]")
{
    ScriptedServer const server(ScriptedResponses{
        ScriptedResponse{"HTTP/1.1 302 Found\r\n"
                         "Location: http://127.0.0.1:{port}/result\r\n"
                         "Content-Length: 0\r\n"
                         "Connection: close\r\n\r\n"},
        ScriptedResponse{"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                         "Content-Length: 11\r\n"
                         "Connection: close\r\n\r\n"
                         R"({"ok":true})"},
    });
    HttpClient client;
    const auto url = make_url(server.port(), "/post");
    char const body[] = R"({"samples":[]})";

    const auto result = client.post(url.c_str(), body, sizeof(body) - 1,
                                    std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, R"({"ok":true})");

    const auto requests = server.requests();
    TEST_ASSERT_EQUAL_UINT(2, requests.size());
    TEST_ASSERT_TRUE(starts_with(requests[0], "POST /post "));
    TEST_ASSERT_NOT_NULL(strstr(requests[0].c_str(), body));
    TEST_ASSERT_TRUE(starts_with(requests[1], "GET /result "));
    TEST_ASSERT_NULL(strstr(requests[1].c_str(), body));
}

TEST_CASE("http client: a POST follows a 307 redirect with POST",
          "[http_client]")
{
    ScriptedServer const server(ScriptedResponses{
        ScriptedResponse{"HTTP/1.1 307 Temporary Redirect\r\n"
                         "Location: http://127.0.0.1:{port}/again\r\n"
                         "Content-Length: 0\r\n"
                         "Connection: close\r\n\r\n"},
        ScriptedResponse{"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                         "Content-Length: 11\r\n"
                         "Connection: close\r\n\r\n"
                         R"({"ok":true})"},
    });
    HttpClient client;
    const auto url = make_url(server.port(), "/post");
    char const body[] = R"({"samples":[]})";

    const auto result = client.post(url.c_str(), body, sizeof(body) - 1,
                                    std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, R"({"ok":true})");

    const auto requests = server.requests();
    TEST_ASSERT_EQUAL_UINT(2, requests.size());
    TEST_ASSERT_TRUE(starts_with(requests[0], "POST /post "));
    TEST_ASSERT_NOT_NULL(strstr(requests[0].c_str(), body));
    TEST_ASSERT_TRUE(starts_with(requests[1], "POST /again "));
    TEST_ASSERT_NOT_NULL(strstr(requests[1].c_str(), body));
}
