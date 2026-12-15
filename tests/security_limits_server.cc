#include "libnavajo/libnavajo.hh"
#include "libnavajo/WebSocket.hh"
#include <cassert>
#include <limits>
#include <stdexcept>
#include <cstdlib>
class Page : public DynamicPage {
public:
  bool getPage(HttpRequest* req, HttpResponse* resp) override {
    return fromString(std::to_string(req->getPayload().size()), resp);
  }
};
class LimitPage : public DynamicPage {
  WebServer& server;
public:
  explicit LimitPage(WebServer& s):server(s){}
  bool getPage(HttpRequest*, HttpResponse* resp) override {server.setMaxRequestBodySize(5); return fromString("ok",resp);}
};
class Echo : public WebSocket {
public:
  Echo():WebSocket(false){}
  void onTextMessage(WebSocketClient* c,const std::string& msg,bool) override { c->sendTextMessage(msg); }
};
int main(int argc,char** argv) {
  if(argc < 2) return 2;
  WebServer server, other; Echo ws, ws2;
  assert(server.getMaxRequestBodySize()==64*1024*1024 && ws.getMaxMessageSize()==16*1024*1024);
  server.setMaxRequestBodySize(3); ws.setMaxMessageSize(3); ws2.setMaxMessageSize(5);
  assert(other.getMaxRequestBodySize()==64*1024*1024 && ws2.getMaxMessageSize()==5);
  bool bad=false;try {server.setMaxRequestBodySize(std::numeric_limits<size_t>::max());} catch(const std::invalid_argument&) {bad=true;} assert(bad&&server.getMaxRequestBodySize()==3);
  bad=false;try {ws.setMaxMessageSize(std::numeric_limits<size_t>::max());} catch(const std::invalid_argument&) {bad=true;} assert(bad&&ws.getMaxMessageSize()==3);
  server.setThreadsPoolSize(4); server.listenIpV4only(); server.setServerPort(std::atoi(argv[1]));
  if(argc>2)server.setUseSSL(true,argv[2]);
  Page page; LimitPage limit(server); DynamicRepository repo; repo.add("/p",&page); repo.add("/limit",&limit); server.addRepository(&repo); server.addWebSocket("ws",&ws); server.addWebSocket("ws2",&ws2);
  server.startService();server.wait();
}
