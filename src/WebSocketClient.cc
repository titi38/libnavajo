//********************************************************
/**
 * @file  WebSocketClient.cc
 *
 * @brief The WebSocket client class
 *        rfc6455 The WebSocket Protocol
 *
 * @author T.Descombes (thierry.descombes@gmail.com)
 *
 * @version 1
 * @date 19/02/16
 */
//********************************************************

#include "libnavajo/nvjSocket.h"
#include "libnavajo/htonll.h"
#include "libnavajo/WebSocket.hh"
#include "libnavajo/WebServer.hh"
#include <condition_variable>
#include <mutex>
#include <map>
#include <exception>
#include <limits>
#include <stdexcept>
#include <cstdint>
#include <vector>
#include <cerrno>

/// Maximum bytes per WebSocket read.
#define BUFSIZE 32768

#ifndef LIBNAVAJO_MAX_WEBSOCKET_MESSAGE_SIZE
/// Default limit on assembled WebSocket messages in bytes.
#define LIBNAVAJO_MAX_WEBSOCKET_MESSAGE_SIZE (16ULL * 1024 * 1024)
#endif
namespace
{
  static_assert(LIBNAVAJO_MAX_WEBSOCKET_MESSAGE_SIZE > 0 &&
                LIBNAVAJO_MAX_WEBSOCKET_MESSAGE_SIZE < std::numeric_limits<size_t>::max(),
                "Invalid WebSocket message limit");
  constexpr size_t defaultMaxWebSocketMessageSize = LIBNAVAJO_MAX_WEBSOCKET_MESSAGE_SIZE;
}


/***********************************************************************/

WebSocket::WebSocket(bool compression): useCompression(compression), useNaggleAlgo(true),
    clientSending_maxLatency(CLIENTSENDING_MAXLATENCY_DEFAULT),
    websocketTimeoutInMilliSecond(DEFAULT_WEBSOCKET_TIMEOUT),
    maxMessageSize(defaultMaxWebSocketMessageSize)
{
  pthread_mutex_init(&webSocketClientList_mutex, NULL);
}

void WebSocket::setMaxMessageSize(size_t bytes)
{
  if (bytes == std::numeric_limits<size_t>::max())
    throw std::invalid_argument("WebSocket message limit is too large");
  maxMessageSize.store(bytes, std::memory_order_relaxed);
}

size_t WebSocket::getMaxMessageSize() const
{
  return maxMessageSize.load(std::memory_order_relaxed);
}

/***********************************************************************/

WebSocketClient::WebSocketClient(WebSocket *ws, HttpRequest *req): websocket(ws), request(req), closing(false), closeStarted(false)
{
  snd_maxLatency=ws->getClientSendingMaxLatency();
  pthread_mutex_init(&sendingQueueMutex, NULL);
  pthread_cond_init(&sendingNotification, NULL);
  pthread_mutex_init(&closeOnce_mutex, NULL);
  gzipcontext.dictInfLength = 0;
  nvj_init_stream(&(gzipcontext.strm_deflate), true);
  noSessionExpiration(request);
  startWebSocketThreads();
};

/***********************************************************************/

void WebSocketClient::sendingThread()
{
  pthread_mutex_lock(&sendingQueueMutex);

  for (;;)
  {
    while (sendingQueue.empty() && !closing)
      pthread_cond_wait(&sendingNotification, &sendingQueueMutex);

    if (closing) break;

    MessageContent *msg = sendingQueue.front();
    sendingQueue.pop();
    pthread_mutex_unlock(&sendingQueueMutex);

    long long msgLatency = (unsigned long long)( std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - msg->date_ms );
    
    if ( msgLatency > snd_maxLatency || !sendMessage(msg))
    {
      free(msg->message);
      free(msg);
      closeSend();
      return;
    }
    free(msg->message);
    free(msg);
    pthread_mutex_lock(&sendingQueueMutex);
  }

  freeSendingQueue();

  pthread_mutex_unlock(&sendingQueueMutex);
}

/***********************************************************************/

void WebSocketClient::receivingThread()
{
  ClientSockData* client = request->getClientSockData();
  bool fragmented = false;
  size_t messageLimit = 0;
  unsigned char fragmentedOpcode = 0;
  std::vector<unsigned char> fragmentedPayload;

  // The socket helper takes seconds and microseconds. Zero keeps the
  // existing socket settings, as before the HTTP upgrade.
  const unsigned timeoutMs = websocket->getWebsocketTimeoutInMilliSecond();
  if (timeoutMs && !setSocketSndRcvTimeout(client->socketId, timeoutMs / 1000,
                                          (timeoutMs % 1000) * 1000L))
  {
    NVJ_LOG->appendUniq(NVJ_ERROR, "WebSocketClient : setSocketSndRcvTimeout error");
    closeRecv();
    return;
  }

  if (! websocket->isUsingNaggleAlgo())
    if (! setSocketNagleAlgo(client->socketId, false)) // Disable Naggle Algorithm
    {
      NVJ_LOG->appendUniq(NVJ_ERROR, "WebSocketClient : setSocketNagleAlgo error");
      closeRecv();
      return;
    }

  // The socket has a receive timeout when configured. Treat EOF and read
  // errors as a connection failure, not as a reason to spin indefinitely.
  const auto readExact = [this, client](unsigned char* dest, size_t length) -> bool
  {
    size_t offset = 0;
    while (offset < length && !closing)
    {
      const size_t remaining = length - offset;
      const size_t count = remaining > BUFSIZE ? BUFSIZE : remaining;
      int n;
      if (client->bio != NULL && client->ssl != NULL)
        n = BIO_read(client->bio, dest + offset, static_cast<int>(count));
      else
      {
        n = recv(client->socketId, dest + offset, count, 0);
        if (n < 0 && errno == EINTR) continue;
      }
      if (n <= 0 || static_cast<size_t>(n) > count) return false;
      offset += static_cast<size_t>(n);
    }
    return offset == length && !closing;
  };

  try
  {
    while (!closing)
    {
      // An idle chat is normal. Wait for the first byte without applying
      // the per-I/O timeout between complete messages. shutdown() wakes
      // poll during teardown. A buffered TLS frame may already be available
      // even when the underlying descriptor is no longer readable.
      if (!fragmented && (!client->bio || !BIO_pending(client->bio)))
      {
        struct pollfd fd = {};
        fd.fd = client->socketId;
        fd.events = POLLIN;
        int ready;
        do {
          ready = poll(&fd, 1, -1);
        } while (ready < 0 && errno == EINTR && !closing);
        if (closing || ready <= 0 || !(fd.revents & POLLIN)) break;
      }
      unsigned char header[2];
      if (!readExact(header, sizeof(header))) break;
      const bool fin = (header[0] & 0x80) != 0;
      const unsigned char opcode = header[0] & 0x0f;
      const bool control = opcode >= 8;

      // The HTTP handshake currently does not negotiate extensions.
      if ((header[0] & 0x70) != 0 || (header[1] & 0x80) == 0 ||
          (opcode != 0 && opcode != 1 && opcode != 2 &&
           opcode != 8 && opcode != 9 && opcode != 10)) break;

      const unsigned char marker = header[1] & 0x7f;
      uint64_t msgLength = marker;
      if (control && (!fin || marker > 125)) break;
      if (marker == 126 || marker == 127)
      {
        unsigned char encoded[8];
        const size_t count = marker == 126 ? 2 : 8;
        if (!readExact(encoded, count)) break;
        msgLength = 0;
        for (size_t i = 0; i < count; ++i)
          msgLength = (msgLength << 8) | encoded[i];
        // RFC 6455 requires minimal encoding and a zero high bit for 64 bits.
        if ((marker == 126 && msgLength < 126) ||
            (marker == 127 && (msgLength < 65536 || (msgLength >> 63)))) break;
      }

      // Validate before allocating or reading the payload, including the
      // cumulative size of a fragmented message.
      // Snapshot at the beginning of each data message; retain that limit
      // across continuation frames, even if the application changes it.
      if (opcode == 1 || opcode == 2)
      {
        if (fragmented) break;
        messageLimit = websocket->getMaxMessageSize();
        if (msgLength > messageLimit) break;
      }
      else if (opcode == 0)
      {
        if (!fragmented || fragmentedPayload.size() > messageLimit ||
            msgLength > messageLimit - fragmentedPayload.size()) break;
      }
      else if (opcode == 8 && msgLength == 1) break;

      unsigned char mask[4];
      if (!readExact(mask, sizeof(mask))) break; // even for an empty frame
      std::vector<unsigned char> frame;
      unsigned char buffer[BUFSIZE];
      size_t received = 0;
      const size_t length = static_cast<size_t>(msgLength);
      while (received < length)
      {
        const size_t remaining = length - received;
        const size_t count = remaining > BUFSIZE ? BUFSIZE : remaining;
        if (!readExact(buffer, count)) break;
        for (size_t i = 0; i < count; ++i)
          buffer[i] ^= mask[(received + i) % 4];
        frame.insert(frame.end(), buffer, buffer + count);
        received += count;
      }
      if (received != length || closing) break;
      frame.push_back(0); // keep a valid pointer for empty messages
      unsigned char* msgContent = frame.data();

      if (opcode == 1 || opcode == 2)
      {
        if (!fin)
        {
          fragmented = true;
          fragmentedOpcode = opcode;
          fragmentedPayload.assign(msgContent, msgContent + length);
        }
        else if (opcode == 1)
          websocket->onTextMessage(this, std::string(reinterpret_cast<char*>(msgContent), length), true);
        else
          websocket->onBinaryMessage(this, msgContent, length, true);
      }
      else if (opcode == 0)
      {
        fragmentedPayload.insert(fragmentedPayload.end(), msgContent, msgContent + length);
        if (fin)
        {
          if (fragmentedOpcode == 1)
            websocket->onTextMessage(this, std::string(fragmentedPayload.empty() ? "" :
                reinterpret_cast<char*>(fragmentedPayload.data()), fragmentedPayload.size()), true);
          else
            websocket->onBinaryMessage(this, fragmentedPayload.empty() ? msgContent :
                fragmentedPayload.data(), fragmentedPayload.size(), true);
          fragmented = false;
          fragmentedOpcode = 0;
          fragmentedPayload.clear();
        }
      }
      else if (opcode == 8)
      {
        if (websocket->onCloseCtrlFrame(this, msgContent, length))
        {
          sendCloseCtrlFrame(msgContent, length);
          break;
        }
      }
      else if (opcode == 9)
      {
        if (websocket->onPingCtrlFrame(this, msgContent, length))
          sendPongCtrlFrame(msgContent, length);
      }
      else if (opcode == 10)
        websocket->onPongCtrlFrame(this, msgContent, length);
    }
  }
  catch (const std::exception&)
  {
    // Allocation or application callback failed. RAII releases frame buffers.
  }

  closeRecv();
}

/***********************************************************************/

/*
 * Ensure closeWS()/closeSend()/closeRecv() run their teardown (free the
 * socket, delete request, delete this) exactly once even if two of them
 * are triggered concurrently from different threads (e.g. a send failure
 * and a receive failure racing each other, or a send failure racing an
 * explicit close from the WebSocket owner). Returns true for the caller
 * that should actually perform the teardown.
 */
// A peer may have detached from the endpoint but still be running its
// last callback. Wait for these closures before the server releases TLS.
namespace {
std::mutex closerMutex;
std::condition_variable closerDone;
std::map<WebSocket*, size_t> closers;
}

void WebSocket::waitForClosers()
{
  std::unique_lock<std::mutex> lock(closerMutex);
  closerDone.wait(lock, [this]{ return !closers.count(this); });
}

bool WebSocketClient::closeOnce()
{
  pthread_mutex_lock(&closeOnce_mutex);
  bool first = !closeStarted;
  if (first) {
    std::lock_guard<std::mutex> lock(closerMutex);
    ++closers[websocket];
  }
  closeStarted = true;
  pthread_mutex_unlock(&closeOnce_mutex);
  return first;
}

void WebSocketClient::interruptSocket()
{
  // Wake a thread blocked in recv()/BIO_read() without freeing the BIO/SSL.
  // The ClientSockData remains alive until every other WebSocket worker that
  // may use it has terminated.
  if (request == NULL)
    return;

  ClientSockData *client = request->getClientSockData();
  if (client != NULL && client->socketId >= 0)
    shutdown(client->socketId, SHUT_RDWR);
}

void WebSocketClient::finalizeClose(bool waitSending, bool waitReceiving)
{
  // closing must be visible before shutdown: after shutdown, blocked I/O wakes
  // up and both workers must take their exit path rather than parse/send more.
  pthread_mutex_lock(&sendingQueueMutex);
  closing = true;
  pthread_cond_broadcast(&sendingNotification);
  pthread_mutex_unlock(&sendingQueueMutex);
  interruptSocket();

  // Never free ClientSockData while a peer worker can still be inside
  // BIO_read()/SSL_write()/send()/recv().
  if (waitSending)
    wait_for_thread(sendingThreadId);
  if (waitReceiving)
    wait_for_thread(receivingThreadId);

  ClientSockData *client = request != NULL ? request->getClientSockData() : NULL;
  if (client != NULL)
    WebServer::freeClientSockData(client);

  if (request != NULL)
  {
    restoreSessionExpiration(request);
    delete request;
    request = NULL;
  }

  WebSocket *endpoint = websocket;
  if (!waitSending || !waitReceiving) pthread_detach(pthread_self());
  delete this;
  std::lock_guard<std::mutex> lock(closerMutex);
  if (--closers.at(endpoint) == 0) closers.erase(endpoint);
  closerDone.notify_all();
}

void WebSocketClient::closeWS()
{
  if (closeOnce()) closeClaimed();
}

void WebSocketClient::closeClaimed()
{
  closing = true;
  websocket->removeClient(this);
  websocket->onClosing(this);

  // Called by an external/owner thread: stop I/O, then join BOTH workers.
  finalizeClose(true, true);
}

void WebSocketClient::closeSend()
{
  if (!closeOnce()) return;

  closing = true;
  websocket->removeClient(this);
  websocket->onClosing(this);

  // Called from sendingThread(): do not join ourselves.  Interrupt RX first,
  // wait until it is out of BIO_read()/recv(), then it is safe to free SSL/BIO.
  finalizeClose(false, true);
}

void WebSocketClient::closeRecv()
{
  if (!closeOnce()) return;

  closing = true;
  websocket->removeClient(this);
  websocket->onClosing(this);

  // Called from receivingThread(): do not join ourselves.  Wake TX and wait
  // for it to leave httpSend()/SSL_write() before freeing ClientSockData.
  finalizeClose(true, false);
}

/***********************************************************************/

void WebSocketClient::noSessionExpiration(HttpRequest *request)
{
  std::string sessionId=request->getSessionId();
  if (sessionId != "")
    HttpSession::noExpiration(request->getSessionId());
}

void WebSocketClient::restoreSessionExpiration(HttpRequest *request)
{
  std::string sessionId=request->getSessionId();
  if (sessionId != "")
    HttpSession::updateExpiration(request->getSessionId());
}

/***********************************************************************/

bool WebSocketClient::sendMessage( const MessageContent *msgContent )
{
  ClientSockData* client = request->getClientSockData();

  unsigned char headerBuffer[10]; // 10 is the max header size
  size_t headerLen=2; // default header size
  unsigned char *msg = NULL;
  size_t msgLen=0;
  bool result = true;

  if (client == NULL)
    return false;

  headerBuffer[0] = (msgContent->fin ? 0x80 : 0x00) | (msgContent->opcode & 0x0f); // FIN & OPCODE:0x1
  if (client->compression == ZLIB)
  {
    headerBuffer[0] |= 0x40; // Set RSV1
    try
    {
      msgLen=nvj_gzip_websocket_v2( &msg, msgContent->message, msgContent->length, &(gzipcontext.strm_deflate));
    }
    catch(...)
    {
      NVJ_LOG->append(NVJ_ERROR, " Websocket: nvj_gzip raised an exception");
      return false;
    }
  }
  else
  {
    msg=msgContent->message;
    msgLen=msgContent->length;
  }


  if (msgLen < 126)
    headerBuffer[1]=msgLen;
  else
  {
    if (msgLen <= 0xFFFF)
    {
      headerBuffer[1]=126;
      *(u_int16_t*)(headerBuffer+2)=htons((u_int16_t)msgLen);
      headerLen+=2;
    }
    else
    {
      headerBuffer[1]=127;
      *(u_int64_t*)(headerBuffer+2)=htonll((u_int64_t)msgLen);
      headerLen+=8;
    }
  }

  if (  !WebServer::httpSend(client, headerBuffer, headerLen)
     || !WebServer::httpSend(client, msg, msgLen) )
    result = false;

  if (client->compression == ZLIB)
    free (msg);

  return result;
}

/***********************************************************************/

void WebSocketClient::addSendingQueue(MessageContent *msgContent)
{
  pthread_mutex_lock(&sendingQueueMutex);
  if (!closing)
    sendingQueue.push(msgContent);
  else
  {
    free(msgContent->message);
    free(msgContent);
  }
  pthread_mutex_unlock(&sendingQueueMutex);
  pthread_cond_broadcast ( &sendingNotification );
}

/***********************************************************************/

void WebSocketClient::sendTextMessage(const std::string &message, bool fin)
{
  MessageContent *msgContent = (MessageContent*)malloc( sizeof(MessageContent) );
  msgContent->opcode=0x1;
  msgContent->message = (unsigned char*) malloc ( message.length() * sizeof (char) );
  message.copy((char*)msgContent->message, message.length());
  msgContent->length=message.length();
  msgContent->fin = fin;
  msgContent->date_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  addSendingQueue(msgContent);
}

/***********************************************************************/

void WebSocketClient::sendBinaryMessage(const unsigned char* message, size_t length, bool fin)
{
  MessageContent *msgContent = (MessageContent*)malloc( sizeof(MessageContent) );
  msgContent->opcode=0x2;
  msgContent->message = (unsigned char*) malloc ( length * sizeof (unsigned char) );
  memcpy(msgContent->message, message, length);
  msgContent->length=length;
  msgContent->fin = fin;
  msgContent->date_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  addSendingQueue(msgContent);
}

/***********************************************************************/

void WebSocketClient::sendPingCtrlFrame(const unsigned char* message, size_t length)
{
  MessageContent *msgContent = (MessageContent*)malloc( sizeof(MessageContent) );
  msgContent->opcode=0x9;
  msgContent->message = (unsigned char*) malloc ( length * sizeof (unsigned char) );
  memcpy(msgContent->message, message, length);
  msgContent->length=length;
  msgContent->fin = true;
  msgContent->date_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  addSendingQueue(msgContent);
}

void WebSocketClient::sendPingCtrlFrame(const std::string &message)
{
  sendPingCtrlFrame((const unsigned char*)message.c_str(), message.length());
}

/***********************************************************************/

void WebSocketClient::sendPongCtrlFrame(const unsigned char* message, size_t length)
{
  MessageContent *msgContent = (MessageContent*)malloc( sizeof(MessageContent) );
  msgContent->opcode=0xa;
  msgContent->message = (unsigned char*) malloc ( length * sizeof (unsigned char) );
  memcpy(msgContent->message, message, length);
  msgContent->length=length;
  msgContent->fin = true;
  msgContent->date_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();

  addSendingQueue(msgContent);
}

void WebSocketClient::sendPongCtrlFrame(const std::string &message)
{
  sendPongCtrlFrame((const unsigned char*)message.c_str(), message.length());
}

/***********************************************************************/

void WebSocketClient::sendCloseCtrlFrame(const unsigned char* message, size_t length)
{
  MessageContent *msgContent = (MessageContent*)malloc( sizeof(MessageContent) );
  msgContent->opcode=0x8;
  msgContent->message = (unsigned char*) malloc ( length * sizeof (unsigned char) );
  memcpy(msgContent->message, message, length);
  msgContent->length=length;
  msgContent->fin = true;
  msgContent->date_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();

  addSendingQueue(msgContent);
}

void WebSocketClient::sendCloseCtrlFrame(const std::string &message)
{
  sendCloseCtrlFrame((const unsigned char*)message.c_str(), message.length());
}

/***********************************************************************/
