// Host tests for `espidfcpp::HttpClient`.
//
// A one-shot POSIX server on the loopback interface answers with a fixed
// response. The case proves the probe reports the status of any completed
// exchange, including one that is not 2xx, without needing TLS or internet.
#include "espidfcpp/http_client.hpp"

#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <utility>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>

#include "unity.h"

namespace {

using thermo::espidfcpp::HttpClient;

// Accepts one connection, reads whatever the client sends, writes `response`,
// and closes. The destructor unblocks accept() before joining.
class OneShotServer {
  public:
    explicit OneShotServer(std::string response)
        : response_(std::move(response))
    {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listener_ < 0) {
            TEST_FAIL_MESSAGE("socket() failed");
            std::abort();
        }

        int reuse = 1;
        (void)::setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &reuse,
                           sizeof(reuse));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        TEST_ASSERT_EQUAL(
            0, ::bind(listener_, reinterpret_cast<sockaddr*>(&address),
                      sizeof(address)));

        socklen_t length = sizeof(address);
        TEST_ASSERT_EQUAL(
            0, ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address),
                             &length));
        port_ = ntohs(address.sin_port);
        TEST_ASSERT_EQUAL(0, ::listen(listener_, 1));
        worker_ = std::thread([this]() { serve(); });
    }

    OneShotServer(OneShotServer const&) = delete;
    OneShotServer& operator=(OneShotServer const&) = delete;
    OneShotServer(OneShotServer&&) = delete;
    OneShotServer& operator=(OneShotServer&&) = delete;

    ~OneShotServer()
    {
        (void)::shutdown(listener_, SHUT_RDWR);
        if (worker_.joinable()) {
            worker_.join();
        }
        ::close(listener_);
    }

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

  private:
    void serve() noexcept
    {
        int const client = ::accept(listener_, nullptr, nullptr);
        if (client < 0) {
            return;
        }
        char request[512];
        (void)::read(client, request, sizeof(request));
        (void)::write(client, response_.data(), response_.size());
        ::close(client);
    }

    int listener_{-1};
    std::uint16_t port_{0};
    std::string response_;
    std::thread worker_;
};

}  // namespace

TEST_CASE("http client: any completed response counts", "[http_client]")
{
    OneShotServer const server(
        "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
        "Connection: close\r\n\r\n");
    HttpClient client;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(server.port()) + "/probe";

    const auto result = client.probe(url.c_str(), std::chrono::seconds{5});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_INT(404, *result);
}

TEST_CASE("http client: an empty URL is rejected", "[http_client]")
{
    HttpClient client;
    const auto result = client.probe("");
    TEST_ASSERT_FALSE(result.has_value());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, result.error());
}
