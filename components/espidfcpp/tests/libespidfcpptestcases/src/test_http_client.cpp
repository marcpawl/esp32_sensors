// Host tests for `espidfcpp::HttpClient`.
//
// A one-shot POSIX server on the loopback interface answers with a fixed
// response. The cases prove the wrapper reports the transport outcome and the
// captured body without interpreting either, so no TLS or internet is needed.
#include "espidfcpp/http_client.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>

#include "unity.h"

namespace {

using thermo::espidfcpp::HttpClient;
using thermo::espidfcpp::HttpClientResponse;
using thermo::espidfcpp::HttpStatusError;
using thermo::espidfcpp::HttpTransportError;

void assert_body(HttpClientResponse const& response, std::string_view expected)
{
    TEST_ASSERT_EQUAL_UINT(expected.size(), response.body.size());
    TEST_ASSERT_EQUAL_CHAR_ARRAY(expected.data(), response.body.data(),
                                 expected.size());
}

// The FreeRTOS linux port ticks from SIGALRM without SA_RESTART, so a signal
// arriving during a POSIX socket call makes it fail with EINTR.
template <typename Operation>
auto retry_eintr(Operation operation) -> decltype(operation())
{
    for (;;) {
        auto const result = operation();
        if (result >= 0 || errno != EINTR) {
            return result;
        }
    }
}

// Accepts one connection, reads whatever the client sends, writes `response`,
// and closes. The destructor unblocks accept() before joining.
class OneShotServer {
  public:
    explicit OneShotServer(std::string response)
        : response_(std::move(response))
    {
        listener_ = retry_eintr(
            [this]() { return ::socket(AF_INET, SOCK_STREAM, 0); });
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
        TEST_ASSERT_EQUAL(
            0, retry_eintr([this]() { return ::listen(listener_, 1); }));
        worker_ = std::thread([this]() { serve(); });
    }

    OneShotServer(OneShotServer const&) = delete;
    OneShotServer& operator=(OneShotServer const&) = delete;
    OneShotServer(OneShotServer&&) = delete;
    OneShotServer& operator=(OneShotServer&&) = delete;

    ~OneShotServer()
    {
        (void)retry_eintr([this]() {
            return ::shutdown(listener_, SHUT_RDWR);
        });
        if (worker_.joinable()) {
            worker_.join();
        }
        ::close(listener_);
    }

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

    // The complete request the worker received: request line, headers, and
    // body. Synchronises with the worker, so it is safe after the response has
    // been delivered.
    [[nodiscard]] std::string request() const
    {
        std::lock_guard<std::mutex> const lock(mutex_);
        return request_;
    }

  private:
    void serve() noexcept
    {
        int const client = retry_eintr(
            [this]() { return ::accept(listener_, nullptr, nullptr); });
        if (client < 0) {
            return;
        }

        std::string request;
        char buffer[512];
        for (;;) {
            std::size_t const header_end = request.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                std::size_t body_length = 0;
                std::size_t const length_at = request.find("Content-Length:");
                if (length_at != std::string::npos && length_at < header_end) {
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
            request_ = std::move(request);
        }
        (void)retry_eintr([&]() {
            return ::write(client, response_.data(), response_.size());
        });
        ::close(client);
    }

    int listener_{-1};
    std::uint16_t port_{0};
    std::string response_;
    mutable std::mutex mutex_;
    std::string request_;
    std::thread worker_;
};

}  // namespace

TEST_CASE("http client: a 200 response is a value with its body",
          "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Content-Length: 11\r\n"
        "Connection: close\r\n\r\n"
        R"({"ok":true})");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    TEST_ASSERT_FALSE(result->body_truncated);
    assert_body(*result, R"({"ok":true})");
}

TEST_CASE("http client: a 200 HTML body is a value, not a judgement",
          "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
        "Content-Length: 14\r\n"
        "Connection: close\r\n\r\n"
        "<h1>error</h1>");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, "<h1>error</h1>");
}

TEST_CASE("http client: a 404 is a status error", "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n"
        "Connection: close\r\n\r\nnot found");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_FALSE(result.has_value());
    const auto* const error = std::get_if<HttpStatusError>(&result.error());
    TEST_ASSERT_NOT_NULL(error);
    TEST_ASSERT_EQUAL_INT(404, error->response.http_status);
    assert_body(error->response, "not found");
}

TEST_CASE("http client: a 500 is a status error", "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n"
        "Connection: close\r\n\r\n");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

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
    std::string const long_body(300, 'x');
    OneShotServer const server(
        "HTTP/1.1 200 OK\r\nContent-Length: 300\r\n"
        "Connection: close\r\n\r\n" +
        long_body);
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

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
    OneShotServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Content-Length: 11\r\n"
        "Connection: close\r\n\r\n"
        R"({"ok":true})");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/post";
    char const body[] = R"({"samples":[]})";

    const auto result = client.post(url.c_str(), body, sizeof(body) - 1,
                                    std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(200, result->http_status);
    assert_body(*result, R"({"ok":true})");

    const std::string request = server.request();
    TEST_ASSERT_TRUE(request.starts_with("POST "));
    TEST_ASSERT_NOT_NULL(strstr(request.c_str(), body));
}

TEST_CASE("http client: a POST 200 HTML body is a value", "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
        "Content-Length: 14\r\n"
        "Connection: close\r\n\r\n"
        "<h1>error</h1>");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/post";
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
