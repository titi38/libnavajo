#!/usr/bin/env python3
"""Isolated regression checks for the patched HTTP parser and WS receive loop.
Run from the libnavajo checkout: python3 /path/to/test_libnavajo_security.py .
Uses mock callbacks and a simulated transport, not a real libnavajo build.
Requires g++ with ASan and UBSan. Tests default and runtime limits.
"""
from pathlib import Path
import sys
import tempfile
import subprocess
repo = Path(sys.argv[1] if len(sys.argv) > 1 else '.')
h=(repo/'src/WebServer.cc').read_text(); w=(repo/'src/WebSocketClient.cc').read_text()
helper=h[h.index('  static_assert(LIBNAVAJO_MAX_HTTP_BODY_SIZE'):h.index('  constexpr size_t HTTP_RECV_BUFFER_SIZE')]
recv=w[w.index('void WebSocketClient::receivingThread()'):w.index('/***********************************************************************/',w.index('void WebSocketClient::receivingThread()'))]
prefix=r'''
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <cstdint>
#include <limits>
#include <cstring>
#include <exception>
#include <cerrno>
#include <algorithm>
#define BUFSIZE 32768
#define LIBNAVAJO_MAX_HTTP_BODY_SIZE (64ULL * 1024 * 1024)
constexpr uint64_t maxWebSocketMessageSize = 16ULL * 1024 * 1024;
struct ClientSockData {int socketId=1; void* bio=nullptr; void* ssl=nullptr;};
struct Request {ClientSockData client; ClientSockData* getClientSockData(){return &client;}};
struct WebSocketClient;
struct WebSocket {
 std::vector<std::string> texts; std::vector<std::vector<unsigned char>> binary;
 size_t limit=maxWebSocketMessageSize;
 size_t getMaxMessageSize(){return limit;}
 bool lowerOnPing=false;
 int pings=0,pongs=0,closes=0;
 int getWebsocketTimeoutInMilliSecond(){return 0;}
 bool isUsingNaggleAlgo(){return true;}
 void onTextMessage(WebSocketClient*, std::string s,bool){texts.push_back(s);}
 void onBinaryMessage(WebSocketClient*,unsigned char* p,size_t n,bool){binary.emplace_back(p,p+n);}
 bool onCloseCtrlFrame(WebSocketClient*,unsigned char*,size_t){++closes;return true;}
 bool onPingCtrlFrame(WebSocketClient*,unsigned char*,size_t){++pings;if(lowerOnPing)limit=1;return true;}
 void onPongCtrlFrame(WebSocketClient*,unsigned char*,size_t){++pongs;}
};
struct WebSocketClient {WebSocket* websocket; Request* request; bool closing=false; int closeCount=0; int sentPong=0,sentClose=0;
 WebSocketClient(WebSocket* w,Request* r):websocket(w),request(r){}
 void receivingThread(); void closeRecv(){++closeCount;closing=true;}
 void sendCloseCtrlFrame(unsigned char*,size_t){++sentClose;} void sendPongCtrlFrame(unsigned char*,size_t){++sentPong;}
};
struct Logger {void appendUniq(int,const char*){}} logger;
#define NVJ_LOG (&logger)
#define NVJ_ERROR 0
bool setSocketSndRcvTimeout(int,int,int){return true;} bool setSocketNagleAlgo(int,bool){return true;}
std::vector<unsigned char> input; size_t cursor=0;
int recv(int,void* p,size_t n,int){size_t k=std::min(std::min(n,input.size()-cursor),size_t(5003)); if(!k)return 0; memcpy(p,input.data()+cursor,k);cursor+=k;return static_cast<int>(k);}
int BIO_read(void*,void* p,int n){return recv(1,p,n,0);}
'''
main=r'''
void pushFrame(unsigned char op, bool fin, const std::string& payload){
 size_t n=payload.size();input.push_back((fin?0x80:0)|op);
 if(n<126)input.push_back(0x80|n); else if(n<65536){input.push_back(0x80|126);input.push_back(n>>8);input.push_back(n&255);} else {input.push_back(0x80|127);for(int i=7;i>=0;--i)input.push_back((uint64_t(n)>>(8*i))&255);}
 unsigned char mask[]={1,2,3,4};input.insert(input.end(),mask,mask+4);
 for(size_t i=0;i<n;++i)input.push_back(static_cast<unsigned char>(payload[i])^mask[i%4]);
}
void reset(){input.clear();cursor=0;}
void run(WebSocket& w,bool tls=false){Request r;if(tls){r.client.bio=&r;r.client.ssl=&r;}WebSocketClient c(&w,&r);c.receivingThread();assert(c.closeCount==1);}
int main(){
 size_t out=0;
 assert(parseContentLength("0",out,defaultMaxHttpBodySize)==0&&out==0);
 assert(parseContentLength("  123\t",out,defaultMaxHttpBodySize)==0&&out==123);
 assert(parseContentLength("000127",out,defaultMaxHttpBodySize)==0&&out==127);
 assert(parseContentLength("67108864",out,defaultMaxHttpBodySize)==0&&out==67108864);
 assert(parseContentLength("67108865",out,defaultMaxHttpBodySize)==413);
 assert(parseContentLength("99999999999999999999999999999",out,defaultMaxHttpBodySize)==413);
 for(auto s:{"", "-1", "+1", "12x", "1 2", "1, 1", "\v1", "999999999999999999999999999x"}) assert(parseContentLength(s,out,defaultMaxHttpBodySize)==400);
 assert(parseContentLength("3",out,3)==0&&out==3);
 assert(parseContentLength("4",out,3)==413);
 assert(parseContentLength("0",out,0)==0&&out==0);
 assert(parseContentLength("1",out,0)==413);
 std::cout<<"HTTP Content-Length: 18 checks passed\n";
 {reset(); WebSocket w;pushFrame(1,true,"");pushFrame(1,true,"hello");run(w);assert(w.texts.size()==2&&w.texts[0].empty()&&w.texts[1]=="hello");}
 {reset(); WebSocket w;pushFrame(2,true,std::string(127,'a'));pushFrame(2,true,std::string(65536,'b'));run(w,true);assert(w.binary.size()==2&&w.binary[0].size()==127&&w.binary[1].size()==65536&&w.binary[1].back()=='b');}
 {reset(); WebSocket w;pushFrame(1,false,"first");pushFrame(9,true,"");pushFrame(0,true,"second");run(w);assert(w.texts.size()==1&&w.texts[0]=="firstsecond"&&w.pings==1);}
 {reset(); WebSocket w;pushFrame(1,false,"");pushFrame(0,true,"");run(w);assert(w.texts.size()==1&&w.texts[0].empty());}
 {reset();WebSocket w;pushFrame(2,false,std::string(maxWebSocketMessageSize,'a'));pushFrame(0,true,"x");run(w);assert(w.binary.empty()&&cursor==input.size()-5);}
 {reset();WebSocket w;input={0x82,0xff,0,0,0,0,1,0,0,1};run(w);assert(w.binary.empty()&&cursor==10);}
 {reset();WebSocket w;input={0x82,0xff,0x80,0,0,0,0,0,0,0};run(w);assert(w.binary.empty()&&cursor==10);}
 {reset();WebSocket w;input={0x82,0xfe,0,125};run(w);assert(w.binary.empty()&&cursor==4);}
 {reset();WebSocket w;input={0x81,1,'x'};run(w);assert(w.texts.empty()&&cursor==2);}
 {reset();WebSocket w;pushFrame(1,true,"truncated");input.pop_back();run(w);assert(w.texts.empty());}
 {reset();WebSocket w;pushFrame(8,true,"");run(w);assert(w.closes==1);}
 {reset();WebSocket w;pushFrame(0,true,"orphan");run(w);assert(w.texts.empty()&&cursor==2);}
 {reset();WebSocket w;pushFrame(2,false,"a");pushFrame(1,true,"b");run(w);assert(w.texts.empty()&&w.binary.empty());}
 {reset();WebSocket w;input={0xc1,0x80,1,2,3,4};run(w);assert(w.texts.empty()&&cursor==2);}
 {reset();WebSocket w;w.limit=3;pushFrame(1,true,"abc");pushFrame(1,true,"abcd");run(w);assert(w.texts.size()==1&&w.texts[0]=="abc");}
 {reset();WebSocket w;w.limit=3;pushFrame(1,false,"ab");pushFrame(9,true,"ping");pushFrame(0,true,"c");run(w);assert(w.texts.size()==1&&w.texts[0]=="abc"&&w.pings==1);}
 {reset();WebSocket w;w.limit=3;pushFrame(1,false,"ab");pushFrame(0,true,"cd");run(w);assert(w.texts.empty());}
 {reset();WebSocket w;w.limit=0;pushFrame(1,true,"");pushFrame(9,true,"ping");pushFrame(1,true,"x");run(w);assert(w.texts.size()==1&&w.texts[0].empty()&&w.pings==1);}
 {reset();WebSocket w;w.limit=3;w.lowerOnPing=true;pushFrame(1,false,"ab");pushFrame(9,true,"ping");pushFrame(0,true,"c");pushFrame(1,true,"ab");run(w);assert(w.texts.size()==1&&w.texts[0]=="abc");}
 std::cout<<"WebSocket: 19 scenarios passed (simulated transport)\n";
}
'''
with tempfile.TemporaryDirectory(prefix='libnavajo-security-test-') as tmp:
    source=Path(tmp)/'test.cc'
    executable=Path(tmp)/'test'
    source.write_text(prefix+helper+recv+main)
    subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-g',str(source),'-o',str(executable)],check=True)
    subprocess.run([str(executable)],check=True)
