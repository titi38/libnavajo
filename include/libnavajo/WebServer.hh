//********************************************************
/**
 * @file  WebServer.hh 
 *
 * @brief WebServer
 *
 * @author T.Descombes (thierry.descombes@gmail.com)
 *
 * @version 1	
 * @date 19/02/15
 */
//********************************************************
 
#ifndef WEBSERVER_HH_
#define WEBSERVER_HH_


#include <stdio.h>
#include <sys/types.h>
#ifdef LINUX
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#include <atomic>
#include <queue>
#include <string>
#include <map>
#include <openssl/ssl.h>
#include <openssl/err.h>

#include "libnavajo/LogRecorder.hh"
#include "libnavajo/IpAddress.hh"
#include "libnavajo/WebRepository.hh"
#include "libnavajo/nvjThread.h"


class WebSocket;
/** @brief Multi-threaded HTTP/HTTPS server with repositories and WebSocket endpoints. */
class WebServer
{
    pthread_t threadWebServer;
    SSL_CTX *sslCtx;
    int s_server_session_id_context;
    static char *certpass;

    int (*tokDecodeCallback) (const std::string& tokb64, std::string& secret, std::string& decoded);
    time_t (*authBearTokDecExpirationCb) (std::string& tokenDecoded);
    int (*authBearTokDecScopesCb) (const std::string& tokenDecoded, const std::string& resourceUrl, std::string& errDescr);
    std::string authBearerRealm;
    bool authBearerEnabled;
    std::string tokDecodeSecret;
    std::queue<ClientSockData *> clientsQueue;
    pthread_cond_t clientsQueue_cond;
    pthread_mutex_t clientsQueue_mutex;

    void initialize_ctx(const char *certfile, const char *cafile, const char *password);
    static int password_cb(char *buf, int num, int rwflag, void *userdata);

    bool isUserAllowed(const std::string &logpassb64, std::string &username);
    bool isTokenAllowed(const std::string &tokb64,
                        const std::string &resourceUrl,
                        std::string &respHeader, bool &forbidden);
    bool isAuthorizedDN(const std::string str);

    size_t recvLine(int client, char *bufLine, size_t);
    size_t recvBytes(int client, char *buffer, size_t requestedLength);
    void clearRecvBuffer(int client);
    // An isolated request/response exchange is used by the experimental H2 adapter.
    struct HttpExchange;
    bool accept_request(ClientSockData* client, bool authSSL, HttpExchange* exchange = nullptr);
    bool acceptHttp2(ClientSockData* client);
    void configureHttp2();
    void runHttp3Loopback() noexcept;
    void fatalError(const char *);
    static std::string getHttpHeader(const char *messageType, const size_t len=0, const bool keepAlive=true, const char *authBearerAdditionalHeaders=NULL, const bool zipped=false, HttpResponse* response=NULL);
    static const char* get_mime_type(const char *name);
    u_short init();

    static std::string getNoContentErrorMsg();
    static std::string getBadRequestErrorMsg();
    static std::string getNotFoundErrorMsg();
    static std::string getInternalServerErrorMsg();
    static std::string getNotImplementedErrorMsg();

    void initPoolThreads();
    inline static void *startPoolThread(void *t)
    {
      static_cast<WebServer *>(t)->poolThreadProcessing();
      pthread_exit(NULL);
      return NULL;
    };
    void poolThreadProcessing();

    bool http2Enabled; // occupies the old, unused httpdAuth field
    
    std::atomic<bool> exiting;
    bool http3Loopback = false;
    struct Run;
    Run *run; // replaces the old size_t counter on supported LP64 targets
    void finish(bool requestStop);
    void untrack(int fd);
    int server_sock [ 3 ];
    size_t nbServerSock;
    
    const static char authStr[];
    const static char authBearerStr[];

    std::map<std::string,time_t> usersAuthHistory;
    pthread_mutex_t usersAuthHistory_mutex;
    std::map<std::string,time_t> tokensAuthHistory;
    pthread_mutex_t tokensAuthHistory_mutex;
    std::map<IpAddress,time_t> peerIpHistory;
    std::map<std::string,time_t> peerDnHistory;
    pthread_mutex_t peerDnHistory_mutex;
    void updatePeerIpHistory(IpAddress&);
    void updatePeerDnHistory(std::string);
    static int verify_callback(int preverify_ok, X509_STORE_CTX *ctx);
    static const int verify_depth;

    static void* startThread(void* );
    void threadProcessing();
    void exit();
    
    static std::string webServerName;
    volatile bool disableIpV4, disableIpV6;
    volatile ushort socketTimeoutInSecond;
    volatile ushort tcpPort;
    volatile size_t threadsPoolSize;
    std::string device;
    
    std::string mutipartTempDirForFileUpload;
    long mutipartMaxCollectedDataLength;
    std::atomic<size_t> maxRequestBodySize;
    
    bool sslEnabled;
    std::string sslCertFile, sslCaFile, sslCertPwd;
    std::vector<std::string> authLoginPwdList;
    bool authPeerSsl;
    std::vector<std::string> authDnList;
    std::vector<IpNetwork> hostsAllowed;
    std::vector<WebRepository *> webRepositories;
    static inline bool is_base64(unsigned char c)
      { return (isalnum(c) || (c == '+') || (c == '/')); };
    static const std::string base64_chars;
    static std::string base64_decode(const std::string& encoded_string);
    static std::string base64_encode(unsigned char const* bytes_to_encode, unsigned int in_len);
    static void closeSocket(ClientSockData* client);
    std::map<std::string, WebSocket *> webSocketEndPoints;
    static std::string SHA1_encode(const std::string& input);
    static const std::string webSocketMagicString;
    static std::string generateWebSocketServerKey(std::string webSocketKey);
    static std::string getHttpWebSocketHeader(const char *messageType, const char* webSocketClientKey, const bool webSocketDeflate);

  public:
    WebServer();

    /** Experimental HTTP/2 over TLS, off by default. Configure before startService().
     * Enabling without a build-time nghttp2 dependency throws std::logic_error.
     * Bearer-auth and client-certificate configurations continue to use HTTP/1.1.
     */
    void setHttp2Enabled(bool enabled = true);
    /** @return Requested HTTP/2 setting; not a guarantee of negotiated ALPN. */
    bool isHttp2Enabled() const { return http2Enabled; }
    /** @return True if this library was compiled with the nghttp2 frontend. */
    static bool isHttp2Supported();
    /** @brief Experimental QUIC mode. Restricts BOTH UDP and TCP to 127.0.0.1.
     * Configure before startService(). Requires TLS and a nonzero port.
     */
    void setHttp3LoopbackEnabled(bool enabled = true);
    /// Return whether this build contains the QUIC frontend.
    static bool isHttp3Supported();

    /**
    * Maximum incoming HTTP request body in bytes, including multipart uploads.
    * Default: 64 MiB (unless overridden at library build time).
    * Zero permits only empty bodies. Changes apply to the next HTTP request.
    * Throws std::invalid_argument if the limit cannot accommodate a trailing NUL.
    */
    void setMaxRequestBodySize(size_t bytes);
    /// Return the configured request body limit in bytes.
    size_t getMaxRequestBodySize() const;
    
    /**
    * Set the web server name in the http header
    * @param name: the new name
    */ 
    inline void setWebServerName(const std::string& name) { webServerName = name; }
    
    /**
    * Set the size of the listener thread pool. 
    * @param nbThread: the number of thread available (Default value: 64)
    */ 
    inline void setThreadsPoolSize(const size_t nbThread) { threadsPoolSize = nbThread; };

    /**
    * Set the tcp port to listen. 
    * @param p: the port number, from 1 to 65535 (Default value: 8080)
    */     
    inline void setServerPort(const ushort p) { tcpPort = p; };

    /**
    * Set the socket server timeout in seconds
    * @param dur: the socket timeout in seconds. 0 for no timeout, or from 1 to 65535 (Default value: 30)
    */
    inline void setSocketTimeoutInSecond(const ushort dur) { socketTimeoutInSecond=dur; };

    /**
    * Set the device to use (work on linux only). 
    * @param d: the device name
    */   
    inline void setDevice(const char* d) { device = d; };
    
    /**
    * Enabled or disabled HTTPS
    * @param ssl: boolean. SSL connections are used if ssl is true.
    * @param certFile: the path to cert file
    * @param certPwd: optional certificat password
    */   
    inline void setUseSSL(bool ssl, const char* certFile = "", const char* certPwd = "")
        { sslEnabled = ssl; sslCertFile = certFile; sslCertPwd = certPwd; };

    /// Check whether TLS is enabled.
    inline bool isUseSSL() { return sslEnabled; };

  /**
    * Enabled or disabled X509 authentification
    * @param a: boolean. X509 authentification is required if a is true.
    * @param caFile: the path to cachain file
    */
    inline void setAuthPeerSSL(const bool a = true, const char* caFile = "") { authPeerSsl = a; sslCaFile = caFile; };

    /// Check whether client certificate authentication is required.
    inline bool isAuthPeerSSL() { return authPeerSsl; };

    /**
    * Restricted X509 authentification to a DN user list. Add this given DN.
    * @param dn: user certificate DN
    */ 
    inline void addAuthPeerDN(const char* dn) { authDnList.push_back(std::string(dn)); };

    /**
    * Enabled http authentification for a given login/password list
    * @param login: user login
    * @param pass : user password
    */ 
    inline void addLoginPass(const char* login, const char* pass) { authLoginPwdList.push_back(std::string(login)+':'+std::string(pass)); };

    /** Configure Bearer authentication before startService(). Checked per request.
     * @param realm Name used in the WWW-Authenticate challenge.
     * @param decodeCallback Verify a compact token. Return zero and populate decoded on success.
     * @param secret Application-supplied verification material, for example a public key.
     * @param expirationCallback Return expiry in epoch seconds, or zero to reject.
     * @param scopesCheckCallback Optional policy for the requested resource. Return zero
     * for access or nonzero for HTTP 403. The decoded format belongs to the application.
     */
    void setAuthBearerDecodeCallbacks(std::string& realm,
                                             int (*decodeCallback) (const std::string& tokb64, std::string& secret, std::string& decoded),
                                             std::string secret,
                                             time_t (*expirationCallback) (std::string& tokenDecoded),
                                             int (*scopesCheckCallback) (const std::string& tokenDecoded, const std::string& resourceUrl, std::string& errDescr));

    /**
    * Set the path to store uploaded files on disk. Used to set the MPFD function.
    * @param pathdir: path to a writtable directory
    */   
    inline void setMutipartTempDirForFileUpload(const std::string& pathdir) { mutipartTempDirForFileUpload = pathdir; };

    /**
    * Set the size of internal MPFD buffer.
    * The buffer is used to store temporary information while parsing field
    * names and other data that identified by any boundaries. In theory some
    * bad man can give you lots of unboundered and eat all your memory. To 
    * except this situation you should tell Parser maximum buffer size. 
    * Note that file content is transferred directly to disk (of selected)
    * without any buffering.
    * @param max: the internal buffer size
    */
    inline void setMutipartMaxCollectedDataLength(const long& max) { mutipartMaxCollectedDataLength = max; };    
    
    /**
    * Add a web repository (containing web pages)
    * @param repo : a pointer to a WebRepository instance
    */  
    void addRepository(WebRepository* repo) 
    {
      if (repo != NULL) 
        webRepositories.push_back(repo);
      else
	fatalError ("addRepository Failed: try to add a NULL pointer repository"); 
    };

    /**
    * Add a websocket
    * @param endPoint : websocket endpoint
    * @param websocket : WebSocket instance
    */  
    void addWebSocket(const std::string endPoint, WebSocket* websocket) 
    { 
      if (websocket != NULL) 
	      webSocketEndPoints[endPoint]=websocket; 
      else
        fatalError ("addWebSocket Failed: try to add a NULL pointer websocket");
    };
    
    /**
    * IpV4 hosts only
    */  
    inline void listenIpV4only() { disableIpV6=true; };
    
    /**
    * IpV6 hosts only
    */  
    inline void listenIpV6only() { disableIpV4=true; };

    /**
    * set network access restriction to webserver. 
    * @param ipnet: an IpNetwork of allowed web client to add
    */   
    inline void addHostsAllowed(const IpNetwork &ipnet) { hostsAllowed.push_back(ipnet); };    
    
    /**
    * Get the list of http client peer IP address. 
    * @return a map of every IP address and last connection to the webserver
    */ 
    inline std::map<IpAddress,time_t>& getPeerIpHistory() { return peerIpHistory; };

    /**
    * Get the list of http client DN (work with X509 authentification)
    * @return a map of every DN and last connection to the webserver
    */ 
    inline std::map<std::string,time_t>& getPeerDnHistory() { return peerDnHistory; };
 
    ~WebServer();
    /// Start the listener and worker pool.
    void startService();
    // Control threads only. Keep repositories and endpoints alive until
    // stopService returns. Never call blocking methods from signal handlers.
    /// Request shutdown and wait for worker completion.
    void stopService();
    /// Wait for service termination without requesting shutdown.
    void wait();
    /// Check whether the service is running.
    bool isRunning();

    /// Send one byte range over the active transport.
    static bool httpSend(ClientSockData *client, const void *buf, size_t len);
    /// Send two successive byte ranges over the active transport.
    static bool httpSend2(ClientSockData *client,
                      const void *buf1, size_t len1,
                      const void *buf2, size_t len2);

    /// Close the connection and release its transport resources.
    inline static void freeClientSockData(ClientSockData *client)
    {
      closeSocket(client);

      if (client->ssl != NULL)
      {
        if ( client->peerDN != NULL )
        {
          delete client->peerDN;
          client->peerDN = NULL;
        }

        if ( client->bio == NULL )
          SSL_free (client->ssl);

        BIO_free_all(client->bio);
        client->ssl = NULL;
        client->bio = NULL;
      }
      free(client);
    };
};

#endif

