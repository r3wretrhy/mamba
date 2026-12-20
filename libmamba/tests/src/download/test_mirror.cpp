// Copyright (c) 2023, QuantStack and Mamba Contributors
//
// Distributed under the terms of the BSD 3-Clause License.
//
// The full license is in the file LICENSE, distributed with this software.

#include <fstream>
#include <string>
#include <typeinfo>

#include <catch2/catch_all.hpp>

#include "mamba/download/downloader.hpp"

#include "../src/download/mirror_impl.hpp"

#ifndef _WIN32
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

// macOS has no MSG_NOSIGNAL; SO_NOSIGPIPE is set on the accepted socket instead.
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

namespace mamba::download
{
    namespace utils
    {
        std::pair<std::string, std::string> split_path_tag(const std::string& path);

        namespace
        {
            TEST_CASE("tar_bz2_extension", "[mamba::download]")
            {
                auto [split_path, split_tag] = split_path_tag("xtensor-0.23.10-h2acdbc0_0.tar.bz2");
                REQUIRE(split_path == "xtensor");
                REQUIRE(split_tag == "0.23.10-h2acdbc0-0");
            }

            TEST_CASE("multiple_parts", "[mamba::download]")
            {
                auto [split_path, split_tag] = split_path_tag("x-tensor-10.23.10-h2acdbc0_0.tar.bz2");
                REQUIRE(split_path == "x-tensor");
                REQUIRE(split_tag == "10.23.10-h2acdbc0-0");
            }

            TEST_CASE("more_multiple_parts", "[mamba::download]")
            {
                auto [split_path, split_tag] = split_path_tag("x-tens-or-10.23.10-h2acdbc0_0.tar.bz2");
                REQUIRE(split_path == "x-tens-or");
                REQUIRE(split_tag == "10.23.10-h2acdbc0-0");
            }

            TEST_CASE("json_extension", "[mamba::download]")
            {
                auto [split_path, split_tag] = split_path_tag("xtensor-0.23.10-h2acdbc0_0.json");
                REQUIRE(split_path == "xtensor-0.23.10-h2acdbc0_0.json");
                REQUIRE(split_tag == "latest");
            }

            TEST_CASE("not_enough_parts", "[mamba::download]")
            {
                REQUIRE_THROWS_AS(split_path_tag("xtensor.tar.bz2"), std::runtime_error);
            }
        }
    }

    namespace
    {
        TEST_CASE("PassThroughMirror", "[mamba::download]")
        {
            std::unique_ptr<Mirror> mir = make_mirror("");
            // `mir_ref` is used here to provide an explicit expression to `typeid`
            // and avoid expression with side effects evaluation warning
            auto& mir_ref = *mir;
            REQUIRE(typeid(mir_ref) == typeid(PassThroughMirror));

            Mirror::request_generator_list req_gen = mir->get_request_generators("", "");
            REQUIRE(req_gen.size() == 1);

            Request req_repodata("some_request_name", MirrorName("mirror_name"), "linux-64/repodata.json");
            MirrorRequest mir_req = req_gen[0](req_repodata, nullptr);

            REQUIRE(mir_req.name == "some_request_name");
            REQUIRE(mir_req.url == "linux-64/repodata.json");
        }

        TEST_CASE("HTTPMirror", "[mamba::download]")
        {
            SECTION("https")
            {
                std::unique_ptr<Mirror> mir = make_mirror("https://conda.anaconda.org/conda-forge");
                // `mir_ref` is used here to provide an explicit expression to `typeid`
                // and avoid expression with side effects evaluation warning
                auto& mir_ref = *mir;
                REQUIRE(typeid(mir_ref) == typeid(HTTPMirror));

                Mirror::request_generator_list req_gen = mir->get_request_generators("", "");
                REQUIRE(req_gen.size() == 1);

                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest mir_req = req_gen[0](req_repodata, nullptr);

                REQUIRE(mir_req.name == "repodata_request");
                REQUIRE(mir_req.url == "https://conda.anaconda.org/conda-forge/linux-64/repodata.json");
            }

            SECTION("http")
            {
                std::unique_ptr<Mirror> mir = make_mirror("http://conda.anaconda.org/conda-forge");
                // `mir_ref` is used here to provide an explicit expression to `typeid`
                // and avoid expression with side effects evaluation warning
                auto& mir_ref = *mir;
                REQUIRE(typeid(mir_ref) == typeid(HTTPMirror));

                Mirror::request_generator_list req_gen = mir->get_request_generators("", "");
                REQUIRE(req_gen.size() == 1);

                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest mir_req = req_gen[0](req_repodata, nullptr);

                REQUIRE(mir_req.name == "repodata_request");
                REQUIRE(mir_req.url == "http://conda.anaconda.org/conda-forge/linux-64/repodata.json");
            }

            SECTION("file")
            {
                std::unique_ptr<Mirror> mir = make_mirror("file://channel_path");
                // `mir_ref` is used here to provide an explicit expression to `typeid`
                // and avoid expression with side effects evaluation warning
                auto& mir_ref = *mir;
                REQUIRE(typeid(mir_ref) == typeid(HTTPMirror));

                Mirror::request_generator_list req_gen = mir->get_request_generators("", "");
                REQUIRE(req_gen.size() == 1);

                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest mir_req = req_gen[0](req_repodata, nullptr);

                REQUIRE(mir_req.name == "repodata_request");
                REQUIRE(mir_req.url == "file://channel_path/linux-64/repodata.json");
            }
        }

        const char* legacy_repodata_token_url = "https://ghcr.io/token?scope=repository:channel-mirrors/conda-forge/linux-64/repodata.json:pull";

        Success challenge_success(std::string header)
        {
            Success success;
            success.transfer.http_status = 401;
            success.www_authenticate = std::move(header);
            return success;
        }

        TEST_CASE("OCIMirror", "[mamba::download]")
        {
            SECTION("Request repodata.json probes the registry then the token realm")
            {
                std::unique_ptr<Mirror> mir = make_mirror("oci://ghcr.io/channel-mirrors/conda-forge");
                // `mir_ref` is used here to provide an explicit expression to `typeid`
                // and avoid expression with side effects evaluation warning
                auto& mir_ref = *mir;
                REQUIRE(typeid(mir_ref) == typeid(OCIMirror));

                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                // challenge, token, manifest, blob
                REQUIRE(req_gen.size() == 4);

                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest challenge = req_gen[0](req_repodata, nullptr);

                REQUIRE(challenge.name == "repodata_request");
                REQUIRE(challenge.url == "https://ghcr.io/v2/");
                REQUIRE(challenge.allow_unauthorized);

                // ghcr.io answers GET /v2/ with a placeholder repository scope.
                // The token request must use the artifact repository, not that placeholder.
                const auto applied = challenge.on_success.value()(challenge_success(
                    R"(Bearer realm="https://ghcr.io/token",service="ghcr.io",scope="repository:user/image:pull")"
                ));
                REQUIRE(applied.has_value());

                MirrorRequest token = req_gen[1](req_repodata, nullptr);
                REQUIRE_FALSE(token.allow_unauthorized);
                REQUIRE(
                    token.url
                    == "https://ghcr.io/token?service=ghcr.io&scope=repository:channel-mirrors/conda-forge/linux-64/repodata.json:pull"
                );

                // Empty token leads to throwing an exception
                REQUIRE_THROWS_AS(req_gen[2](req_repodata, nullptr), std::invalid_argument);
                REQUIRE_THROWS_AS(req_gen[3](req_repodata, nullptr), std::invalid_argument);

                // The probe is cached: the next artifact skips GET /v2/.
                Mirror::request_generator_list again = mir->get_request_generators(
                    "noarch/repodata.json",
                    ""
                );
                REQUIRE(again.size() == 3);
                Request req_noarch("noarch_request", MirrorName("mirror_name"), "noarch/repodata.json");
                REQUIRE(
                    again[0](req_noarch, nullptr).url
                    == "https://ghcr.io/token?service=ghcr.io&scope=repository:channel-mirrors/conda-forge/noarch/repodata.json:pull"
                );
            }

            SECTION("Harbor realm is used instead of /token")
            {
                std::unique_ptr<Mirror> mir = make_mirror(
                    "oci://harbor.example/channel-mirrors/conda-forge"
                );
                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest challenge = req_gen[0](req_repodata, nullptr);
                REQUIRE(challenge.url == "https://harbor.example/v2/");

                const auto applied = challenge.on_success.value()(challenge_success(
                    "Bearer realm=\"https://harbor.example/service/token\",service=\"harbor-registry\""
                ));
                REQUIRE(applied.has_value());
                REQUIRE(
                    req_gen[1](req_repodata, nullptr).url
                    == "https://harbor.example/service/token?service=harbor-registry&scope=repository:channel-mirrors/conda-forge/linux-64/repodata.json:pull"
                );
            }

            SECTION("missing bearer challenge keeps the legacy token URL")
            {
                std::unique_ptr<Mirror> mir = make_mirror("oci://ghcr.io/channel-mirrors/conda-forge");
                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest challenge = req_gen[0](req_repodata, nullptr);
                const auto applied = challenge.on_success.value()(
                    challenge_success(R"(Basic realm="harbor")")
                );
                REQUIRE(applied.has_value());
                REQUIRE(req_gen[1](req_repodata, nullptr).url == legacy_repodata_token_url);
            }

            SECTION("unquoted and mixed challenges")
            {
                std::unique_ptr<Mirror> mir = make_mirror("oci://ghcr.io/channel-mirrors/conda-forge");
                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );

                const auto applied = req_gen[0](req_repodata, nullptr)
                                         .on_success.value()(challenge_success(
                                             "Basic realm=\"x\", bearer realm=https://ghcr.io/token, service=ghcr.io"
                                         ));
                REQUIRE(applied.has_value());
                REQUIRE(
                    req_gen[1](req_repodata, nullptr).url
                    == "https://ghcr.io/token?service=ghcr.io&scope=repository:channel-mirrors/conda-forge/linux-64/repodata.json:pull"
                );
            }

            SECTION("realm that already has a query string")
            {
                std::unique_ptr<Mirror> mir = make_mirror(
                    "oci://example.test/channel-mirrors/conda-forge"
                );
                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                const auto applied = req_gen[0](req_repodata, nullptr)
                                         .on_success.value()(challenge_success(
                                             R"(Bearer realm="https://example.test/token?account=anon",service="example.test")"
                                         ));
                REQUIRE(applied.has_value());
                REQUIRE(
                    req_gen[1](req_repodata, nullptr).url
                    == "https://example.test/token?account=anon&service=example.test&scope=repository:channel-mirrors/conda-forge/linux-64/repodata.json:pull"
                );
            }

            SECTION("registry port is kept")
            {
                std::unique_ptr<Mirror> mir = make_mirror("oci://registry.example:5000/org/channel");
                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/repodata.json",
                    ""
                );
                Request req_repodata(
                    "repodata_request",
                    MirrorName("mirror_name"),
                    "linux-64/repodata.json"
                );
                MirrorRequest challenge = req_gen[0](req_repodata, nullptr);
                REQUIRE(challenge.url == "https://registry.example:5000/v2/");
                REQUIRE(challenge.allow_unauthorized);
            }

            SECTION("Request spec with sha")
            {
                std::unique_ptr<Mirror> mir = make_mirror("oci://ghcr.io/channel-mirrors/conda-forge");
                auto& mir_ref = *mir;
                REQUIRE(typeid(mir_ref) == typeid(OCIMirror));

                Mirror::request_generator_list req_gen = mir->get_request_generators(
                    "linux-64/pandoc-3.2-ha770c72_0.conda",
                    "418348076c1a39170efb0bdc8a584ddd11e9ed0ff58ccd905488d3f165ca98ba"
                );
                // challenge, token, blob (manifest is skipped when the sha is known)
                REQUIRE(req_gen.size() == 3);

                Request req_spec(
                    "pandoc_request",
                    MirrorName("mirror_name"),
                    "linux-64/pandoc-3.2-ha770c72_0.conda"
                );
                MirrorRequest challenge = req_gen[0](req_spec, nullptr);
                REQUIRE(challenge.url == "https://ghcr.io/v2/");
                const auto applied = challenge.on_success.value()(
                    challenge_success(R"(Bearer realm="https://ghcr.io/token",service="ghcr.io")")
                );
                REQUIRE(applied.has_value());
                REQUIRE(
                    req_gen[1](req_spec, nullptr).url
                    == "https://ghcr.io/token?service=ghcr.io&scope=repository:channel-mirrors/conda-forge/linux-64/pandoc:pull"
                );

                // Empty token leads to throwing an exception
                REQUIRE_THROWS_AS(req_gen[2](req_spec, nullptr), std::invalid_argument);
            }
        }

#ifndef _WIN32
        // Minimal registry: 401 on /v2/ with a Harbor-style realm, HTML on /token.
        class LocalOciRegistry
        {
        public:

            LocalOciRegistry()
            {
                m_listen = ::socket(AF_INET, SOCK_STREAM, 0);
                if (m_listen < 0)
                {
                    return;
                }
                const int opt = 1;
                ::setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                addr.sin_port = 0;
                if (::bind(m_listen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
                    || ::listen(m_listen, 16) != 0)
                {
                    ::close(m_listen);
                    m_listen = -1;
                    return;
                }

                socklen_t len = sizeof(addr);
                if (::getsockname(m_listen, reinterpret_cast<sockaddr*>(&addr), &len) != 0)
                {
                    ::close(m_listen);
                    m_listen = -1;
                    return;
                }
                m_port = ntohs(addr.sin_port);
                m_thread = std::thread([this]() { serve(); });
            }

            ~LocalOciRegistry()
            {
                m_stop.store(true);
                if (m_listen >= 0)
                {
                    ::shutdown(m_listen, SHUT_RDWR);
                    ::close(m_listen);
                    m_listen = -1;
                }
                if (m_thread.joinable())
                {
                    m_thread.join();
                }
            }

            LocalOciRegistry(const LocalOciRegistry&) = delete;
            LocalOciRegistry& operator=(const LocalOciRegistry&) = delete;

            [[nodiscard]] auto port() const -> int
            {
                return static_cast<int>(m_port);
            }

        private:

            void serve()
            {
                while (!m_stop.load())
                {
                    const int fd = ::accept(m_listen, nullptr, nullptr);
                    if (fd < 0)
                    {
                        break;
                    }
#ifdef SO_NOSIGPIPE
                    const int nosigpipe = 1;
                    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &nosigpipe, sizeof(nosigpipe));
#endif
                    handle(fd);
                    ::close(fd);
                }
            }

            static void send_all(int fd, std::string_view data)
            {
                while (!data.empty())
                {
                    const ssize_t sent = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
                    if (sent <= 0)
                    {
                        return;
                    }
                    data.remove_prefix(static_cast<std::size_t>(sent));
                }
            }

            static void
            respond(int fd, int status, std::string_view reason, std::string_view headers, std::string_view body)
            {
                std::string msg = "HTTP/1.1 " + std::to_string(status) + " ";
                msg.append(reason);
                msg += "\r\n";
                msg.append(headers);
                msg += "Content-Length: " + std::to_string(body.size()) + "\r\n";
                msg += "Connection: close\r\n\r\n";
                msg.append(body);
                send_all(fd, msg);
            }

            void handle(int fd) const
            {
                std::string req;
                char buf[1024];
                while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536)
                {
                    const ssize_t got = ::recv(fd, buf, sizeof(buf), 0);
                    if (got <= 0)
                    {
                        break;
                    }
                    req.append(buf, static_cast<std::size_t>(got));
                }
                const auto line_end = req.find("\r\n");
                const auto request_line = req.substr(0, line_end);
                const auto sp1 = request_line.find(' ');
                const auto sp2 = request_line.find(' ', sp1 == std::string::npos ? 0 : sp1 + 1);
                std::string target;
                if (sp1 != std::string::npos && sp2 != std::string::npos)
                {
                    target = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
                }
                std::string path = target;
                std::string query;
                if (const auto qpos = target.find('?'); qpos != std::string::npos)
                {
                    path = target.substr(0, qpos);
                    query = target.substr(qpos + 1);
                }

                const bool authed = req.find("Authorization: Bearer sekret") != std::string::npos;
                if (path == "/v2/" || path == "/v2")
                {
                    const std::string challenge = std::string(
                                                      "WWW-Authenticate: Bearer realm=\"http://127.0.0.1:"
                                                  )
                                                  + std::to_string(static_cast<unsigned>(m_port))
                                                  + "/service/token\",service=\"harbor-registry\"\r\n";
                    respond(fd, 401, "Unauthorized", challenge, "{\"errors\":[]}");
                    return;
                }
                if (path == "/token")
                {
                    respond(fd, 200, "OK", "Content-Type: text/html\r\n", "<html>not json</html>");
                    return;
                }
                if (path == "/service/token")
                {
                    const bool service_ok = query.find("service=harbor-registry")
                                            != std::string::npos;
                    const bool scope_ok = query.find("repodata.json") != std::string::npos
                                          && query.find("user/image") == std::string::npos;
                    if (!service_ok || !scope_ok)
                    {
                        respond(fd, 400, "Bad Request", "", query);
                        return;
                    }
                    respond(fd, 200, "OK", "Content-Type: application/json\r\n", "{\"token\":\"sekret\"}");
                    return;
                }
                if (path.find("/manifests/latest") != std::string::npos)
                {
                    if (!authed)
                    {
                        respond(fd, 401, "Unauthorized", "", "");
                        return;
                    }
                    respond(
                        fd,
                        200,
                        "OK",
                        "Content-Type: application/json\r\n",
                        "{\"layers\":[{\"mediaType\":\"application/vnd.conda.repodata.v1+json\",\"digest\":\"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"size\":14}]}"
                    );
                    return;
                }
                if (path.find("/blobs/sha256:") != std::string::npos)
                {
                    if (!authed)
                    {
                        respond(fd, 401, "Unauthorized", "", "");
                        return;
                    }
                    respond(fd, 200, "OK", "Content-Type: application/octet-stream\r\n", "hello-repodata");
                    return;
                }
                respond(fd, 404, "Not Found", "", path);
            }

            int m_listen = -1;
            std::uint16_t m_port = 0;
            std::atomic<bool> m_stop{ false };
            std::thread m_thread;
        };

        TEST_CASE("OCIMirror follows the bearer realm over HTTP", "[mamba::download]")
        {
            REQUIRE(::setenv("NO_PROXY", "127.0.0.1,localhost", 1) == 0);
            REQUIRE(::setenv("no_proxy", "127.0.0.1,localhost", 1) == 0);

            LocalOciRegistry registry;
            REQUIRE(registry.port() > 0);
            const std::string base = "http://127.0.0.1:" + std::to_string(registry.port());
            const auto filename = std::string("/tmp/mamba-oci-challenge-")
                                  + std::to_string(registry.port());

            mirror_map mirrors;
            REQUIRE(mirrors.add_unique_mirror(
                "local-oci",
                std::make_unique<OCIMirror>(base, "org/channel", "pull")
            ));

            Request request(
                "repodata",
                MirrorName("local-oci"),
                "linux-64/repodata.json",
                filename,
                false,
                true
            );
            RemoteFetchParams params;
            params.connect_timeout_secs = 5;
            const Result result = download(std::move(request), mirrors, params, {});
            if (!result)
            {
                FAIL(result.error().message);
            }

            std::ifstream in(filename);
            const std::string body(
                (std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>()
            );
            REQUIRE(body == "hello-repodata");
            ::unlink(filename.c_str());
        }
#endif

        TEST_CASE("nullptr", "[mamba::download]")
        {
            std::unique_ptr<Mirror> mir = make_mirror("ghcr.io/channel-mirrors/conda-forge");
            REQUIRE(mir == nullptr);
        }
    }
}
