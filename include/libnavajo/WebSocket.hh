//****************************************************************************
/**
 * @file  WebSocket.hh 
 *
 * @brief The Http WebSocket class
 *
 * @author T.Descombes (descombes@lpsc.in2p3.fr)
 *
 * @version 1	
 * @date 27/01/16
 */
//****************************************************************************

#ifndef WEBSOCKET_HH_
#define WEBSOCKET_HH_

#include <algorithm>
#include <atomic>
#include <list>
#include <string>

#include "libnavajo/WebServer.hh"
#include "libnavajo/WebSocketClient.hh"

// Max latency allowed is fixed to 500ms by default
/// Default maximum queue latency in milliseconds.
#define CLIENTSENDING_MAXLATENCY_DEFAULT 500
/// Default socket I/O timeout in milliseconds.
#define DEFAULT_WEBSOCKET_TIMEOUT 750

class WebSocket
{
    friend class WebServer;
    void waitForClosers();
    std::list<WebSocketClient*> webSocketClientList;
    pthread_mutex_t webSocketClientList_mutex;
    bool useCompression;
    bool useNaggleAlgo;
    unsigned short clientSending_maxLatency;
    ushort websocketTimeoutInMilliSecond;
    std::atomic<size_t> maxMessageSize;

  public:
    /// Create a WebSocket endpoint with the requested compression preference.
    WebSocket(bool compression=true);

    /**
    * Maximum incoming text or binary message size in bytes, per endpoint.
    * Includes all fragments; control frames have their own RFC 6455 limit.
    * Default: 16 MiB (unless overridden at library build time).
    * Zero permits empty data messages only. Changes apply to the next message.
    * Throws std::invalid_argument if the limit cannot accommodate a trailing NUL.
    */
    void setMaxMessageSize(size_t bytes);
    /// Return the maximum assembled message length in bytes.
    size_t getMaxMessageSize() const;

    virtual ~WebSocket()
    {
      // Free all request, close all sockets
      removeAllClients();
      pthread_mutex_destroy(&webSocketClientList_mutex);
    }

    /**
    * Callback on new websocket client connection
    * @param request: the http request object
    */
    virtual bool onOpening(HttpRequest* request) { (void)request; return true; };

    /**
    * Callback before closing websocket client connection
    * @param client Connected WebSocket client.
    */
    virtual void onClosing(WebSocketClient* client) { (void)client; };

    /**
    * Callback on new text message
    * @param client Connected WebSocket client.
    * @param message: the message
    * @param fin: is the current message finished ?
    */ 
    virtual void onTextMessage(WebSocketClient* client, const std::string &message, const bool fin)
    { (void)client; (void)message; (void)fin; };

    /**
    * Callback on new binary message
    * @param client Connected WebSocket client.
    * @param message: the binary message
    * @param len: the message length
    * @param fin: is the current message finished ?
    */ 
    virtual void onBinaryMessage(WebSocketClient* client, const unsigned char* message, size_t len, const bool fin)
    { (void)client; (void)message; (void)len; (void)fin; };
    
    /**
    * Handle a Pong frame from the peer.
    * @param client Connected WebSocket client.
    * @param message: the message
    * @param len: the message length
    */     
    virtual void onPongCtrlFrame(WebSocketClient* client, const unsigned char* message, size_t len)
    { (void)client; (void)message; (void)len; };

    /**
    * Handle an incoming Ping frame.
    * @param client Connected WebSocket client.
    * @param message: the message
    * @param len: the message length
    * @return true to send an automatic pong reply message
    */     
    virtual bool onPingCtrlFrame(WebSocketClient* client, const unsigned char* message, size_t len)
    { (void)client; (void)message; (void)len; return true; };
    
    /**
    * Callback on client close notification
    * @param client Connected WebSocket client.
    * @param message Close frame payload.
    * @param len Payload length in bytes.
    * @return true to send an automatic close reply message
    */ 
    virtual bool onCloseCtrlFrame(WebSocketClient* client, const unsigned char* message, size_t len)
    { (void)client; (void)message; (void)len; return true; };


    /**
    * Send Text Message to all connected clients
    * @param message: the message content
    * @param fin: is-it the final fragment of the message ?
    */
    inline void sendBroadcastTextMessage(const std::string &message, bool fin=true)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); it++)
          (*it)->sendTextMessage(message, fin);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    };

    /**
    * Send Binary Message to all connected clients
    * @param message: the message content
    * @param length: the message length
    * @param fin: is-it the final fragment of the message ?
    */
    inline void sendBroadcastBinaryMessage(const unsigned char *message, size_t length, bool fin = true)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); it++)
        (*it)->sendBinaryMessage(message, length, fin);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    };

    /**
    * Send Close Message Notification to all connected clients
    * @param message Close payload.
    * @param length: the message length
    */
    inline void sendBroadcastCloseCtrlFrame(const unsigned char *message, size_t length)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); it++)
        (*it)->sendCloseCtrlFrame(message, length);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    };

    /**
    * Send Close Message Notification to all connected clients
    * @param reasonMsg: the message content
    */
    inline void sendBroadcastCloseCtrlFrame(const std::string &reasonMsg = "")
    {
      sendBroadcastCloseCtrlFrame((const unsigned char*)reasonMsg.c_str(), reasonMsg.length());
    }

    /**
    * Send Ping Message Notification to all connected clients
    * @param message: the message content
    * @param length: the message length
    */
    inline void sendBroadcastPingCtrlFrame(const unsigned char *message, size_t length)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); it++)
        (*it)->sendPingCtrlFrame(message, length);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    };

    /**
    * Send Ping Message Notification to all connected clients
    * @param message: the message content
    */
    inline void sendBroadcastPingCtrlFrame(const std::string &message)
    {
      sendBroadcastPingCtrlFrame((const unsigned char*)message.c_str(), message.length());
    }

    /**
    * Send Pong Message Notification to all connected clients
    * @param message: the message content
    * @param length: the message length
    */
    inline void sendBroadcastPongCtrlFrame(const unsigned char *message, size_t length)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); it++)
        (*it)->sendPongCtrlFrame(message, length);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    }

    /**
    * Send Pong Message Notification to all connected clients
    * @param message: the message content
    */
    inline void sendBroadcastPongCtrlFrame(const std::string &message)
    {
      sendBroadcastPongCtrlFrame((const unsigned char*)message.c_str(), message.length());
    }

    /**
    * New Websocket Connection Request
    * create a new websocket client if onOpening() return true
    * @param request: the http request object
    */
    inline void newConnectionRequest(HttpRequest* request)
    {
      pthread_mutex_lock(&webSocketClientList_mutex);

      if (onOpening(request))
        webSocketClientList.push_back(new WebSocketClient(this, request));
      else
        WebServer::freeClientSockData( request->getClientSockData() );

      pthread_mutex_unlock(&webSocketClientList_mutex);
    };

    /**
    * Remove and close all Websocket client's Connection
    *
    * DEADLOCK FIX: WebSocketClient::closeWS() joins (wait_for_thread) that
    * client's own sending/receiving threads. Those threads can, on a send or
    * receive failure, call back into WebSocket::removeClient() (via
    * closeSend()/closeRecv()) which needs webSocketClientList_mutex. The
    * previous implementation called closeWS() while still holding that same
    * mutex: this thread then blocks in wait_for_thread() waiting for the
    * client thread to exit, while the client thread blocks trying to lock
    * the mutex this thread is holding - a deadlock. It reproduces only when
    * a client's send/receive fails at the same time the server (or this
    * WebSocket) is being shut down, e.g. WebServer::exit(), which is exactly
    * why it showed up as an intermittent hang rather than every time.
    *
    * Fix: only ever touch webSocketClientList itself under the lock; do the
    * actual closeWS()/thread-joins after releasing it.
    */
    inline void removeAllClients()
    {
      pthread_mutex_lock(&webSocketClientList_mutex);
      std::list<WebSocketClient*> clientsToClose;
      // Claim under the list lock. A peer that has already claimed its
      // teardown will remove itself and is covered by waitForClosers().
      for (auto it = webSocketClientList.begin(); it != webSocketClientList.end();) {
        auto client = it++;
        if ((*client)->closeOnce())
          clientsToClose.splice(clientsToClose.end(), webSocketClientList, client);
      }
      pthread_mutex_unlock(&webSocketClientList_mutex);

      for (std::list<WebSocketClient*>::iterator it = clientsToClose.begin(); it != clientsToClose.end(); ++it)
        (*it)->closeClaimed();
    }

    /**
    * Remove a given Websocket client from the tracked list.
    * @param client: the websocket client
    * @param cs (deprecated, ignored): this used to let a caller that already
    * held webSocketClientList_mutex skip locking again. That pattern is what
    * caused the shutdown deadlock described above (see removeAllClients()),
    * so this method now always locks internally; the parameter is kept only
    * for source compatibility with existing callers.
    */
    inline void removeClient(WebSocketClient *client, bool cs=false)
    {
      (void)cs;
      pthread_mutex_lock(&webSocketClientList_mutex);
      std::list<WebSocketClient*>::iterator it = std::find(webSocketClientList.begin(), webSocketClientList.end(), client);
      if (it != webSocketClientList.end())
        webSocketClientList.erase(it);
      pthread_mutex_unlock(&webSocketClientList_mutex);
    }

    /**
    * Remove and close a given Websocket client
    * @param request: the related http request object
    *
    * Same fix as removeAllClients(): find and detach the client under the
    * lock, then call closeWS() (which joins its threads) after releasing it.
    */
    inline void removeClient(HttpRequest *request)
    {
      WebSocketClient *clientToClose = NULL;

      pthread_mutex_lock(&webSocketClientList_mutex);
      for (std::list<WebSocketClient*>::iterator it = webSocketClientList.begin(); it != webSocketClientList.end(); ++it)
      {
        if ((*it)->getHttpRequest() == request && (*it)->closeOnce())
        {
          clientToClose = *it;
          webSocketClientList.erase(it);
          break;
        }
      }
      pthread_mutex_unlock(&webSocketClientList_mutex);

      if (clientToClose != NULL)
        clientToClose->closeClaimed();
    }

    /**
    * Get the compression behavior: data compression allowed or not
    *  @return true if compression is allowed
    */
    inline bool isUsingCompression()
    {
      return useCompression;
    }

    /**
    * Set if client should compress data (if it's supported by browser) or not
    * @param compression: true to compress
    */
    inline void setUseCompression(bool compression)
    {
      useCompression = compression;
    }

    /**
    * Get if client socket behavior: Naggle Algorithm is used or not
    * @return true if enabled
    */
    inline bool isUsingNaggleAlgo()
    {
      return useNaggleAlgo;
    }

    /**
    * Set if client socket should use the Naggle Algorithm
    * @param naggle: true if enabled
    */
    inline void setUseNaggleAlgo(bool naggle)
    {
      useNaggleAlgo=naggle;
    }

    /**
    * Get the maximum latency allowed to send data
    * @return the latency in milliseconds
    */
    inline unsigned short getClientSendingMaxLatency()
    {
      return clientSending_maxLatency;
    }

    /**
    * Set the maximum latency allowed to the clients to send data
    * @param ms: the latency in milliseconds
    */
    inline void setClientSendingMaxLatency(unsigned short ms)
    {
      clientSending_maxLatency=ms;
    }

    /**
    * Get the websocket timeout value in milliseconds
    * @return the value in milliseconds
    */
    inline ushort getWebsocketTimeoutInMilliSecond()
    {
      return websocketTimeoutInMilliSecond;
    }

    /**
    * Set the socket I/O timeout for new WebSocket clients. Waiting between
    * complete messages does not consume this timeout. Reads within a frame
    * or fragmented message and writes still use the socket timeout.
    * @param ms Timeout in milliseconds, or zero to keep the HTTP socket settings.
    */
    inline void setWebsocketTimeoutInMilliSecond(unsigned short ms)
    {
      websocketTimeoutInMilliSecond=ms;
    }

};

#endif

