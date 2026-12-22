#include "libnavajo/libnavajo.hh"
#include "libnavajo/WebSocket.hh"
#include <cassert>
#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono;
struct Repository : WebRepository {
  std::promise<void> entered, resume;
  std::atomic<int> freed{0};
  bool getFile(HttpRequest*, HttpResponse* r) override {
    entered.set_value();
    resume.get_future().wait();
    r->setContent(reinterpret_cast<unsigned char*>(strdup("ok")),2);
    return true;
  }
  void freeFile(unsigned char *p) override { free(p); ++freed; }
};

int connectLocal(unsigned short port) {
  sockaddr_in a{};
  a.sin_family=AF_INET;
  a.sin_port=htons(port);
  a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
  for (int i=0;i<500;++i) {
    int fd=socket(AF_INET,SOCK_STREAM,0);
    assert(fd>=0);
    if (!connect(fd,reinterpret_cast<sockaddr*>(&a),sizeof(a))) return fd;
    close(fd);
    std::this_thread::sleep_for(milliseconds(5));
  }
  std::abort();
}
void sendRequest(int fd, const std::string& s) {
  assert(send(fd,s.data(),s.size(),0)==static_cast<ssize_t>(s.size()));
}
}

int main(int argc, char **argv) {
  assert(argc==3);
  const unsigned short port=std::atoi(argv[1]);
  // One worker is held inside a repository. The other sockets remain queued.
  for (int n=0;n<6;++n) {
    Repository repo;
    WebServer s;
    s.listenIpV4only();
    s.setServerPort(port);
    s.setThreadsPoolSize(1);
    s.setSocketTimeoutInSecond(0);
    s.addRepository(&repo);
    s.stopService();
    s.wait();
    s.startService();
    s.startService();
    int fd=connectLocal(port);
    sendRequest(fd,"GET /page HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
    assert(repo.entered.get_future().wait_for(seconds(2))==std::future_status::ready);
    int queued=connectLocal(port);
    std::atomic<unsigned> finished{0};
    std::thread waiter([&]{s.wait(); ++finished;});
    std::thread stop1([&]{s.stopService(); ++finished;});
    std::thread stop2([&]{s.stopService(); ++finished;});
    while(s.isRunning()) std::this_thread::yield();
    std::this_thread::sleep_for(milliseconds(15));
    assert(!finished);
    repo.resume.set_value();
    stop1.join(); stop2.join(); waiter.join();
    assert(finished==3 && repo.freed==1);
    s.stopService(); s.wait();
    close(fd); close(queued);
    // Reuse the same object with an idle client and no read timeout.
    s.startService();
    fd=connectLocal(port);
    std::this_thread::sleep_for(milliseconds(20));
    s.stopService();
    close(fd);
    for(int i=0;i<8;i++){ s.startService(); s.stopService(); }
  }
  {
    WebServer tls;
    tls.setServerPort(port);
    tls.listenIpV4only();
    tls.setUseSSL(true,argv[2]);
    tls.setSocketTimeoutInSecond(0);
    tls.setThreadsPoolSize(2);
    tls.startService();
    int fd=connectLocal(port);
    std::this_thread::sleep_for(milliseconds(80));
    tls.stopService();
    close(fd);
  }
  {
    WebSocket ws(false);
    WebServer s;
    s.listenIpV4only();
    s.setServerPort(port);
    s.setThreadsPoolSize(2);
    s.addWebSocket("ws",&ws);
    s.startService();
    int fd=connectLocal(port);
    sendRequest(fd,"GET /ws HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                   "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
    char b[512]={};
    struct timeval deadline = {3, 0};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline)) == 0);
    std::string response;
    while (response.find("\r\n\r\n") == std::string::npos) {
      const ssize_t n = recv(fd, b, sizeof(b), 0);
      assert(n > 0);
      response.append(b, n);
    }
    assert(response.find("HTTP/1.1 101 ") == 0);
    // Wait longer than the default 750 ms, then send a masked Ping.
    // Split the header to exercise the millisecond conversion as well.
    std::this_thread::sleep_for(milliseconds(1100));
    sendRequest(fd, std::string(1, char(0x89)));
    std::this_thread::sleep_for(milliseconds(40));
    const unsigned char ping[] = {0x81, 1, 2, 3, 4, 'x' ^ 1};
    sendRequest(fd, std::string(reinterpret_cast<const char*>(ping), sizeof(ping)));
    unsigned char pong[3];
    assert(recv(fd, pong, sizeof(pong), MSG_WAITALL) == 3);
    assert(pong[0] == 0x8a && pong[1] == 1 && pong[2] == 'x');
    // Stopping the service must also wake an idle WebSocket reader.
    s.stopService();
    close(fd);
  }
  puts("OK: in-flight HTTP, concurrent stop/wait, queued sockets, restart, stalled TLS, WebSocket");
}
