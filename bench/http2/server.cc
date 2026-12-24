/** @file server.cc
 * @brief Loopback-only benchmark fixture for libNavajo's HTTP/2 frontend.
 */
#include "libnavajo/libnavajo.hh"
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <string>

namespace {
constexpr size_t bulkBytes = 512 * 1024;
/** @brief Generate a malloc-owned response with minimal application overhead. */
class Bulk : public DynamicPage {
public:
    bool getPage(HttpRequest*, HttpResponse* r) override {
        auto* p = static_cast<unsigned char*>(std::malloc(bulkBytes));
        if (!p) return false;
        std::memset(p, 'a', bulkBytes);
        r->setContent(p,bulkBytes);
        r->setMimeType("application/octet-stream");
        return true;
    }
};
/** @brief Confirm the complete upload length without echoing the full upload. */
class Upload : public DynamicPage {
public:
    bool getPage(HttpRequest* q, HttpResponse* r) override {
        r->setMimeType("text/plain");
        return fromString(std::to_string(q->getPayload().size()),r);
    }
};
}
int main(int argc,char** argv) {
    if (argc != 3 || !WebServer::isHttp2Supported()) return 2;
    sigset_t signals;
    sigemptyset(&signals); sigaddset(&signals,SIGTERM); sigaddset(&signals,SIGINT);
    if (pthread_sigmask(SIG_BLOCK,&signals,nullptr)) return 2;
    WebServer s;
    s.listenIpV4only(); s.addHostsAllowed(IpNetwork("127.0.0.1/32"));
    s.setServerPort(std::atoi(argv[1])); s.setThreadsPoolSize(4);
    s.setSocketTimeoutInSecond(10);
    s.setUseSSL(true,argv[2]); s.setHttp2Enabled();
    Bulk bulk; Upload upload; DynamicRepository repo;
    repo.add("/bulk",&bulk); repo.add("/upload",&upload); s.addRepository(&repo);
    s.startService(); int signo = 0;
    if (sigwait(&signals,&signo)) return 2;
    s.stopService(); s.wait();
}
