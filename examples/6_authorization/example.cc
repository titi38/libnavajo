/** @file example.cc
 * @brief Two HTTPS resources protected by libNavajo Bearer callbacks.
 */
#include "libnavajo/libnavajo.hh"
#include "libnavajo/LogStdOutput.hh"
#include "jwt_demo.hh"
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <pthread.h>

namespace {
/// Serve a fixed JSON response after authorization succeeds.
class Resource final : public DynamicPage {
    const std::string content;
public:
    explicit Resource(std::string json): content(json) {}
    bool getPage(HttpRequest* request, HttpResponse* response) override {
        response->addSpecificHeader("Cache-Control: no-store");
        if (request->getRequestType()!=GET_METHOD) {
            response->setHttpReturnCode(405);
            response->addSpecificHeader("Allow: GET");
            return fromString("GET required",response);
        }
        response->setMimeType("application/json");
        return fromString(content,response);
    }
};
}

int main(int argc,char** argv) {
    char* end=nullptr;
    long port=argc>1 ? std::strtol(argv[1],&end,10) : 8446;
    if (argc>2 || port<1 || port>65535 || (end && *end)) {
        std::cerr << "Usage: ./authorization-demo [port]\n";
        return 2;
    }
    std::ifstream pem(".demo/verify.pem");
    const std::string publicKey((std::istreambuf_iterator<char>(pem)),std::istreambuf_iterator<char>());
    if (publicKey.empty() || !std::ifstream(".demo/server.pem")) {
        std::cerr << "Run make keys in examples/6_authorization first.\n";
        return 2;
    }
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals,SIGINT);
    sigaddset(&signals,SIGTERM);
    if (pthread_sigmask(SIG_BLOCK,&signals,nullptr)) return 1;
    NVJ_LOG->addLogOutput(new LogStdOutput);
    int status=0;
    {
        Resource profile(R"({"resource":"profile","access":"granted"})");
        Resource admin(R"({"resource":"admin","access":"granted"})");
        DynamicRepository api;
        api.add("api/profile",&profile);
        api.add("api/admin",&admin);

        WebServer server;
        server.listenIpV4only();
        server.addHostsAllowed(IpNetwork("127.0.0.1/32"));
        server.setThreadsPoolSize(4);
        server.setServerPort(static_cast<unsigned short>(port));
        server.setUseSSL(true,".demo/server.pem");
        std::string realm="navajo-demo";
        server.setAuthBearerDecodeCallbacks(realm,demo::decode_auth_bearer_token,
                                             publicKey,demo::get_expiration,demo::scopes_check);
        server.addRepository(&api);
        server.startService();
        std::cout << "HTTPS demo: https://127.0.0.1:" << port
                  << "/api/profile and /api/admin. Ctrl+C to stop." << std::endl;
        int signal=0;
        status=sigwait(&signals,&signal)!=0;
        server.stopService();
    }
    LogRecorder::freeInstance();
    return status;
}
