/*
 * SPDX-FileCopyrightText: 2026 The Pistache Authors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <pistache/client.h>
#include <pistache/endpoint.h>
#include <pistache/http.h>
#include <pistache/router.h>

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

using namespace Pistache;

namespace
{
    constexpr int HandlerDelayMs = 1200;

    // Answers from a worker thread, the way an asynchronous handler does: the
    // request has been parsed and dispatched, the transport thread is free
    // again, and the response is still being produced.
    void slowHandler(const Rest::Request&, Http::ResponseWriter writer)
    {
        std::thread([writer = std::move(writer)]() mutable {
            std::this_thread::sleep_for(std::chrono::milliseconds(HandlerDelayMs));
            writer.send(Http::Code::Ok, "slow");
        }).detach();
    }
} // namespace

TEST(http_slow_handler_test, response_survives_the_request_timeout_sweep)
{
    const Address address(IP::any(), Port(0));
    Http::Endpoint server(address);

    // The idle-peer sweep runs every 500ms. With a 50ms header timeout it fires
    // at least twice while the handler above is still working, so before the fix
    // the client is told 408 Request Timeout and the response is thrown away.
    auto opts = Http::Endpoint::options()
                    .threads(1)
                    .headerTimeout(std::chrono::milliseconds(50))
                    .bodyTimeout(std::chrono::milliseconds(50))
                    .keepaliveTimeout(std::chrono::milliseconds(50));
    server.init(opts);

    auto router = std::make_shared<Rest::Router>();
    Rest::Routes::Get(*router, "/slow", Rest::Routes::bind(&slowHandler));
    server.setHandler(router->handler());
    server.serveThreaded();

    const std::string server_address = "localhost:" + server.getPort().toString();

    Http::Experimental::Client client;
    client.init();

    auto response = client.get(server_address + "/slow")
                        .timeout(std::chrono::milliseconds(5000))
                        .send();

    int code = 0;
    std::string body;
    response.then(
        [&code, &body](Http::Response rsp) {
            code = static_cast<int>(rsp.code());
            body = rsp.body();
        },
        Async::IgnoreException);

    Async::Barrier<Http::Response> barrier(response);
    barrier.wait_for(std::chrono::seconds(10));

    client.shutdown();
    server.shutdown();

    EXPECT_EQ(code, static_cast<int>(Http::Code::Ok));
    EXPECT_EQ(body, "slow");
}
