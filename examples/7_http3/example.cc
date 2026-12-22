/**
 * @file example.cc
 * @brief Serve one dynamic repository over HTTP/3, optional HTTP/2 and HTTP/1.1.
 * Run from examples/7_http3 after make. The PEM stays outside the repository.
 */
#include "libnavajo/libnavajo.hh"
#include "libnavajo/LogStdOutput.hh"
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <pthread.h>

namespace {
/** @brief Serve the demo page and optionally advertise the local UDP endpoint. */
class Index final : public DynamicPage {
    const std::string html;
    const std::string alternative;
public:
    Index(std::istream& source, unsigned port, bool advertise)
      : html(std::istreambuf_iterator<char>(source), std::istreambuf_iterator<char>()),
        alternative(advertise ? "Alt-Svc: h3=\":" + std::to_string(port) + "\"; ma=30" : "") {
        if (html.empty()) throw std::runtime_error("Run from examples/7_http3 with index.html present");
    }
    bool getPage(HttpRequest*, HttpResponse* response) override {
        response->setMimeType("text/html; charset=utf-8");
        response->addSpecificHeader("Cache-Control: no-store");
        if (!alternative.empty()) response->addSpecificHeader(alternative);
        return fromString(html, response);
    }
};

/** @brief Keep one request counter shared by TCP workers and the QUIC worker. */
class Info final : public DynamicPage {
    std::atomic<unsigned long> requests{0};
public:
    bool getPage(HttpRequest*, HttpResponse* response) override {
        response->setMimeType("application/json");
        response->addSpecificHeader("Cache-Control: no-store");
        // These are server capabilities. Observe the actual protocol on the client.
        return fromString(std::string("{\"http3\":true,\"http2\":") +
            (WebServer::isHttp2Supported() ? "true" : "false") +
            ",\"request\":" + std::to_string(++requests) + "}", response);
    }
};

/** @brief Return the exact submitted bytes, including embedded NULs. */
class Echo final : public DynamicPage {
public:
    bool getPage(HttpRequest* request, HttpResponse* response) override {
        if (request->getRequestType() != POST_METHOD) {
            response->setHttpReturnCode(405);
            response->addSpecificHeader("Allow: POST");
            return fromString("POST required", response);
        }
        const auto& data = request->getPayload();
        response->setMimeType("application/octet-stream");
        response->addSpecificHeader("Cache-Control: no-store");
        if (data.empty()) return noContent(response);
        return fromString(std::string(data.begin(), data.end()), response);
    }
};
}

int main(int argc, char** argv) {
    char* end = nullptr;
    long port = argc > 1 ? std::strtol(argv[1], &end, 10) : 8443;
    if (port < 1 || port > 65535 || (end && *end) || argc > 3 ||
        (argc == 3 && std::string(argv[2]) != "--advertise")) {
        std::cerr << "Usage: ./example [port [--advertise]]\n";
        return 2;
    }
    if (!WebServer::isHttp3Supported()) {
        std::cerr << "Rebuild libNavajo with -DLIBNAVAJO_HTTP3=ON\n";
        return 2;
    }
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &signals, nullptr)) return 1;
    NVJ_LOG->addLogOutput(new LogStdOutput);
    int status = 0;
    try {
        if (!std::ifstream(".tls/server.pem")) throw std::runtime_error("Run make cert first");
        std::ifstream source("index.html", std::ios::binary);
        Index index(source, static_cast<unsigned>(port), argc == 3);
        Info info;
        Echo echo;
        DynamicRepository pages;
        pages.add("index.html", &index);
        pages.add("api/info", &info);
        pages.add("api/echo", &echo);

        // Destroy the server before its repository and pages.
        WebServer server;
        server.setServerPort(static_cast<unsigned short>(port));
        server.setUseSSL(true, ".tls/server.pem");
        server.setMaxRequestBodySize(1024 * 1024);
        server.setThreadsPoolSize(4);
        if (WebServer::isHttp2Supported()) server.setHttp2Enabled();
        server.setHttp3LoopbackEnabled();
        server.addRepository(&pages);
        server.startService();
        std::cout << "Starting https://127.0.0.1:" << port << "/ (TCP + UDP)\n"
                  << "curl --http3-only --cacert .tls/cert.pem -i https://127.0.0.1:"
                  << port << "/api/info\nCtrl+C to stop." << std::endl;
        int signal = 0;
        status = sigwait(&signals, &signal) != 0;
        server.stopService();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        status = 1;
    }
    LogRecorder::freeInstance();
    return status;
}
