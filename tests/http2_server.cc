#include "libnavajo/libnavajo.hh"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#include <stdexcept>
#include <signal.h>
#include <fstream>
#include <iterator>

class EchoPage : public DynamicPage {
public:
    bool getPage(HttpRequest* req, HttpResponse* resp) override {
        std::string header;
        req->getExtraHeader("x-example",header);
        if (req->getParameter("id") == "auth") header = req->getHttpAuthUsername();
        resp->setMimeType("text/plain");
        resp->addCookie("sample","ok");
        return fromString(std::string(req->getUrl())+"|"+req->getParameter("id")+"|"+
                          std::to_string(req->getPayload().size())+"|"+header,resp);
    }
};
class MultipartPage : public DynamicPage {
public:
    bool getPage(HttpRequest* q, HttpResponse* r) override {
        if (!q->isMultipartContent()) return false;
        auto *file = q->getMPFDparser()->GetField("file");
        if (!file || file->GetType() != MPFD::Field::FileType) return false;
        std::ifstream in(file->GetTempFileName(), std::ios::binary);
        if (!in) return false;
        r->setMimeType("application/octet-stream");
        return fromString(std::string(std::istreambuf_iterator<char>(in),
                                      std::istreambuf_iterator<char>()), r);
    }
};
class LargePage : public DynamicPage {
public:
    bool getPage(HttpRequest*, HttpResponse* resp) override {
        resp->setMimeType("text/plain");
        return fromString(std::string(200000,'a'),resp);
    }
};
// Exact binary round-trip exercises the transferred request/response buffers.
class BinaryPage : public DynamicPage {
public:
    bool getPage(HttpRequest* q, HttpResponse* r) override {
        const auto& data = q->getPayload();
        auto* p = static_cast<unsigned char*>(std::malloc(data.size()+1));
        if (!p) return false;
        if (!data.empty()) std::memcpy(p,data.data(),data.size());
        r->setContent(p,data.size()); r->setMimeType("application/octet-stream");
        return true;
    }
};
// A custom repository can reuse its own storage immediately after freeFile.
// This must keep the conservative copy path, not the malloc adoption path.
class ReusableRepository : public WebRepository {
    std::string storage;
public:
    bool getFile(HttpRequest* q, HttpResponse* r) override {
        if (std::string(q->getUrl()) != "custom") return false;
        storage = std::string(200000,'a') + q->getParameter("id");
        r->setContent(reinterpret_cast<unsigned char*>(&storage[0]),storage.size());
        r->setMimeType("application/octet-stream");
        return true;
    }
    void freeFile(unsigned char*) override {}
};
int main(int argc,char** argv) {
    if (argc != 4) return 2;
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals,SIGTERM); sigaddset(&signals,SIGINT);
    if (pthread_sigmask(SIG_BLOCK,&signals,nullptr)) return 2;
    WebServer server;
    const bool quic = std::string(argv[3]) == "h3";
    if (!quic && !WebServer::isHttp2Supported()) {
        try { server.setHttp2Enabled(); }
        catch (const std::logic_error&) { return 77; }
        return 2;
    }
    server.listenIpV4only();
    if (quic) server.setHttp3LoopbackEnabled();
    else server.addHostsAllowed(IpNetwork("127.0.0.1/32"));
    server.setServerPort(std::atoi(argv[1]));
    server.setThreadsPoolSize(4);
    server.setUseSSL(true,argv[2]);
    server.setHttp2Enabled(WebServer::isHttp2Supported() && std::string(argv[3]) != "disabled");
    if (std::string(argv[3]) == "auth") server.addLoginPass("user","pass");
    EchoPage page; LargePage large; BinaryPage binary; ReusableRepository custom;
    MultipartPage multipart;
    DynamicRepository repo;
    repo.add("/multipart",&multipart);
    repo.add("/echo",&page); repo.add("/large",&large); repo.add("/binary",&binary);
    server.addRepository(&repo); server.addRepository(&custom);
    server.startService();
    int received = 0;
    if (sigwait(&signals,&received)) return 2;
    server.stopService();
    server.wait();
}
