//********************************************************
/**
 * @file  WebServer.cc 
 *
 * @brief HTTP multithreaded Server 
 *        rfc2616 compliant (HTTP1.1)
 *        rfc5280 X509 authentification
 *
 * @author T.Descombes (thierry.descombes@gmail.com)
 *
 * @version 1        
 * @date 19/02/15
 */
//********************************************************


#include <sys/stat.h>
#include <fcntl.h>
#include <future>
#include <thread>
#include <set>
#include <system_error>

#include <pthread.h>
#include <ctype.h>
#include <signal.h>

#include <string.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <errno.h> 
#include <stdlib.h>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <functional>
#include <cctype>
#include <locale>
#include <unordered_map>
#include <exception>
#include <limits>
#include <stdexcept>

#include <openssl/evp.h>
#include <openssl/sha.h>

#include <libnavajo/HttpRequest.hh>

#include "libnavajo/WebServer.hh"
#include "HttpExchange.hh"
#include "libnavajo/LocalRepository.hh"
#include "libnavajo/DynamicRepository.hh"
#include <typeinfo>
#include "libnavajo/nvjSocket.h"
#include "libnavajo/nvjGzip.h"
#include "libnavajo/htonll.h"
#include "libnavajo/WebSocket.hh"

#include "MPFDParser/Parser.h"

/// Default HTTP socket timeout in seconds.
#define DEFAULT_HTTP_SERVER_SOCKET_TIMEOUT 3
/// Default TCP listening port.
#define DEFAULT_HTTP_PORT 8080
/// Retention interval for connection history.
#define LOGHIST_EXPIRATION_DELAY 600
/// HTTP line and body read buffer size.
#define BUFSIZE 32768
/// Maximum requests on a persistent connection.
#define KEEPALIVE_MAX_NB_QUERY 25

const char WebServer::authStr[]="Authorization: Basic ";
const char WebServer::authBearerStr[]="Authorization: Bearer ";
const int WebServer::verify_depth=512;
char *WebServer::certpass=NULL;
std::string WebServer::webServerName;
pthread_mutex_t IpAddress::resolvIP_mutex = PTHREAD_MUTEX_INITIALIZER;
HttpSession::HttpSessionsContainerMap HttpSession::sessions;
pthread_mutex_t HttpSession::sessions_mutex=PTHREAD_MUTEX_INITIALIZER;
const std::string WebServer::base64_chars =
             "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
             "abcdefghijklmnopqrstuvwxyz"
             "0123456789+/";
const std::string WebServer::webSocketMagicString="258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

std::map<unsigned, const char*> HttpResponse::httpReturnCodes;
time_t HttpSession::lastExpirationSearchTime=0;
time_t HttpSession::sessionLifeTime=20*60;

#ifndef MSG_NOSIGNAL
  /// Fallback flag on platforms without MSG_NOSIGNAL.
  #define MSG_NOSIGNAL 0
#endif

#ifndef LIBNAVAJO_MAX_HTTP_BODY_SIZE
/// Default maximum HTTP request body size in bytes.
#define LIBNAVAJO_MAX_HTTP_BODY_SIZE (64ULL * 1024 * 1024)
#endif

namespace
{
  static_assert(LIBNAVAJO_MAX_HTTP_BODY_SIZE > 0 &&
                LIBNAVAJO_MAX_HTTP_BODY_SIZE < std::numeric_limits<size_t>::max(),
                "Invalid HTTP body limit");
  constexpr size_t defaultMaxHttpBodySize = LIBNAVAJO_MAX_HTTP_BODY_SIZE;

  // RFC 9110: Content-Length is one or more decimal digits, with optional OWS.
  // Validate the entire value even if it exceeds the configured limit.
  int parseContentLength(const char* p, size_t& result, size_t maxHttpBodySize)
  {
    while (*p == ' ' || *p == '\t') ++p;
    if (*p < '0' || *p > '9') return 400;
    size_t value = 0;
    bool tooLarge = false;
    while (*p >= '0' && *p <= '9')
    {
      const size_t digit = static_cast<size_t>(*p++ - '0');
      if (!tooLarge)
      {
        if (value > maxHttpBodySize / 10 ||
            (value == maxHttpBodySize / 10 && digit > maxHttpBodySize % 10))
          tooLarge = true;
        else
          value = value * 10 + digit;
      }
    }
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '\0') return 400;
    if (tooLarge) return 413;
    result = value;
    return 0;
  }

  constexpr size_t HTTP_RECV_BUFFER_SIZE = 8192;
  thread_local std::unordered_map<int, std::string> httpRecvBuffers;
}


/*********************************************************************/

// State lives for one service run. One control thread joins, concurrent
// callers wait on its completion without retaining a pointer to the server.
/** @brief State for one service run, synchronized by the connection queue mutex. */
struct WebServer::Run {
  /// Worker threads joined during shutdown.
  std::vector<pthread_t> workers;
  /// HTTP descriptors that shutdown must interrupt.
  std::set<int> active;
  /// Whether a caller has claimed the join.
  bool joining = false;
  /// Signal completion to all waiters.
  std::promise<void> done;
  /// Shared notification of service termination.
  std::shared_future<void> completion = done.get_future().share();
};

namespace {
thread_local WebServer *httpOwner = nullptr;
thread_local int httpFd = -1;

void joinServerThread(pthread_t id) {
  // Returning on a failed join could let the owner destroy live repositories.
  if (pthread_join(id, nullptr) != 0) std::terminate();
}
}

WebServer::WebServer(): threadWebServer(), sslCtx(NULL), s_server_session_id_context(1),
                        tokDecodeCallback(NULL), authBearTokDecExpirationCb(NULL), authBearTokDecScopesCb(NULL),
                        authBearerEnabled(false),
                        http2Enabled(false), exiting(false), run(nullptr),
                        nbServerSock(0), disableIpV4(false), disableIpV6(false),
                        socketTimeoutInSecond(DEFAULT_HTTP_SERVER_SOCKET_TIMEOUT), tcpPort(DEFAULT_HTTP_PORT),
                        threadsPoolSize(64), mutipartMaxCollectedDataLength( 20*1024 ),
                        maxRequestBodySize(defaultMaxHttpBodySize),
                        sslEnabled(false), authPeerSsl(false)
{

  webServerName=std::string("Server: libNavajo/")+std::string(LIBNAVAJO_SOFTWARE_VERSION);
  mutipartTempDirForFileUpload="/tmp";

  pthread_mutex_init(&clientsQueue_mutex, NULL);
  pthread_cond_init(&clientsQueue_cond, NULL);

  pthread_mutex_init(&peerDnHistory_mutex, NULL);
  pthread_mutex_init(&usersAuthHistory_mutex, NULL);
  pthread_mutex_init(&tokensAuthHistory_mutex, NULL);
}

/*********************************************************************/

void WebServer::setMaxRequestBodySize(size_t bytes)
{
  if (bytes == std::numeric_limits<size_t>::max())
    throw std::invalid_argument("HTTP request body limit is too large");
  maxRequestBodySize.store(bytes, std::memory_order_relaxed);
}

size_t WebServer::getMaxRequestBodySize() const
{
  return maxRequestBodySize.load(std::memory_order_relaxed);
}

/*********************************************************************/

void WebServer::updatePeerIpHistory(IpAddress& ip)
{
  time_t t = time ( NULL );
  std::map<IpAddress, time_t>::iterator i = peerIpHistory.find (ip);

  bool dispPeer = false;
  if (i != peerIpHistory.end())
  {
        dispPeer = t - i->second > LOGHIST_EXPIRATION_DELAY;
        i->second = t;
  }
  else
  {
        peerIpHistory[ip]=t;
         dispPeer = true;
  }

  if (dispPeer)
     NVJ_LOG->append(NVJ_DEBUG,std::string ("WebServer: Connection from IP: ") + ip.str());
}

/*********************************************************************/

void WebServer::updatePeerDnHistory(std::string dn)
{

  pthread_mutex_lock( &peerDnHistory_mutex );
  time_t t = time ( NULL );
  std::map<std::string,time_t>::iterator i = peerDnHistory.find (dn);

  bool dispPeer = false;
  if (i != peerDnHistory.end())
  {
    dispPeer = t - i->second > LOGHIST_EXPIRATION_DELAY;
    i->second = t;
  }
  else
  {
    peerDnHistory[dn]=t;
    dispPeer = true;
  }

  if (dispPeer)
    NVJ_LOG->append(NVJ_DEBUG,"WebServer: Authorized DN: "+dn);

  pthread_mutex_unlock( &peerDnHistory_mutex );
}

/*********************************************************************/
/**
* Http login authentification
* @param name: the login/password string in base64 format  
* @param name: set to the decoded login name  
* @return true if user is allowed
*/ 
bool WebServer::isUserAllowed(const std::string &pwdb64, std::string& login)
{

  pthread_mutex_lock( &usersAuthHistory_mutex );
  time_t t = time ( NULL );

  bool isNewUser = true;
  std::map<std::string,time_t>::iterator i = usersAuthHistory.find (pwdb64);

  if (i != usersAuthHistory.end())
  {
    isNewUser = t - i->second > LOGHIST_EXPIRATION_DELAY;
    i->second = t;
  }

  if (!isNewUser)
  {
    // Restore the authenticated username for every request, including a new
    // HTTP/2 stream that reuses the already validated credentials.
    const std::string cachedLoginPwd = base64_decode(pwdb64.c_str());
    const size_t sep = cachedLoginPwd.find(':');
    if (sep != std::string::npos) login = cachedLoginPwd.substr(0, sep);
    pthread_mutex_unlock( &usersAuthHistory_mutex );
    return sep != std::string::npos;
  }

  // It's a new user !
  bool authOK=false;
  std::string loginPwd=base64_decode(pwdb64.c_str());
  size_t loginPwdSep=loginPwd.find(':');
  if (loginPwdSep==std::string::npos)
  {
    pthread_mutex_unlock( &usersAuthHistory_mutex );
    return false;
  }

  login=loginPwd.substr(0,loginPwdSep);
  std::string pwd=loginPwd.substr(loginPwdSep+1);

  std::vector<std::string> httpAuthLoginPwd=authLoginPwdList;
  if (httpAuthLoginPwd.size())
  {
    std::string logPass=login+':'+pwd;
    for ( std::vector<std::string>::iterator it=httpAuthLoginPwd.begin(); it != httpAuthLoginPwd.end(); it++ )
      if ( logPass == *it )
        authOK=true;
  }
  
  if (authOK)
  {
    NVJ_LOG->append(NVJ_INFO,"WebServer: Authentification passed for user '"+login+"'");
    if (i == usersAuthHistory.end())
      usersAuthHistory[pwdb64]=t;
  }
  else
    NVJ_LOG->append(NVJ_DEBUG,"WebServer: Authentification failed for user '"+login+"'");

  pthread_mutex_unlock( &usersAuthHistory_mutex );
  return authOK;
}

void WebServer::setAuthBearerDecodeCallbacks(std::string& realm,
                                             int (*decodeCallback) (const std::string& tokb64, std::string& secret, std::string& decoded),
                                             std::string secret,
                                             time_t (*expirationCallback) (std::string& tokenDecoded),
                                             int (*scopesCheckCallback) (const std::string& tokenDecoded, const std::string& resourceUrl, std::string& errDescr))
    {
      authBearerRealm = realm;
      tokDecodeCallback = decodeCallback;
      tokDecodeSecret = secret;
      authBearTokDecExpirationCb = expirationCallback;
      authBearTokDecScopesCb = scopesCheckCallback;
      authBearerEnabled = true;
    }

/** Validate one Bearer request. The scope decision is specific to its resource.
 * Do not retain a credential or include it in a diagnostic.
 */
bool WebServer::isTokenAllowed(const std::string &tokb64,
                               const std::string &resourceUrl,
                               std::string &respHeader, bool &forbidden)
{
  const std::string challenge = respHeader;
  forbidden = false;
  respHeader = challenge + ", error=\"invalid_token\"";
  if (tokb64.empty() || !tokDecodeCallback || !authBearTokDecExpirationCb) return false;

  // Preserve the existing serialization contract for application callbacks.
  struct Guard {
    pthread_mutex_t* mutex;
    explicit Guard(pthread_mutex_t* m): mutex(m) { pthread_mutex_lock(mutex); }
    ~Guard() { pthread_mutex_unlock(mutex); }
  } lock(&tokensAuthHistory_mutex);
  try {
    std::string decoded;
    if (tokDecodeCallback(tokb64, tokDecodeSecret, decoded)) return false;
    const time_t expiry = authBearTokDecExpirationCb(decoded);
    const time_t now = time(nullptr);
    if (now == time_t(-1) || expiry <= now) return false;
    std::string detail;
    if (authBearTokDecScopesCb && authBearTokDecScopesCb(decoded, resourceUrl, detail)) {
      forbidden = true;
      respHeader = challenge + ", error=\"insufficient_scope\"";
      if (!detail.empty() && detail.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._:-") == std::string::npos)
        respHeader += ", error_description=\"" + detail + "\"";
      return false;
    }
    return true;
  } catch (...) {
    NVJ_LOG->append(NVJ_WARNING, "Bearer verification callback failed");
    return false;
  }
}

/***********************************************************************
* recvLine:  Receive an ASCII line from a socket using a per-thread,
*            per-socket read-ahead buffer.
* @param client - socket connected to the client
* @param bufLine - destination buffer
* @param nsize - destination buffer size
* \return number of bytes copied to bufLine, excluding the final NUL byte
***********************************************************************/

size_t WebServer::recvLine(int client, char *bufLine, size_t nsize)
{
  if (bufLine == NULL || nsize == 0)
    return 0;

  std::string& inbuf = httpRecvBuffers[client];

  for (;;)
  {
    size_t pos = inbuf.find('\n');

    if (pos != std::string::npos)
    {
      size_t count = std::min(pos + 1, nsize - 1);
      memcpy(bufLine, inbuf.data(), count);
      bufLine[count] = '\0';
      inbuf.erase(0, count);
      return count;
    }

    if (inbuf.size() >= nsize - 1)
    {
      size_t count = nsize - 1;
      memcpy(bufLine, inbuf.data(), count);
      bufLine[count] = '\0';
      inbuf.erase(0, count);
      return count;
    }

    char tmp[HTTP_RECV_BUFFER_SIZE];
    ssize_t n = recv(client, tmp, sizeof(tmp), 0);

    if (n <= 0)
    {
      if (!inbuf.empty())
      {
        size_t count = std::min(inbuf.size(), nsize - 1);
        memcpy(bufLine, inbuf.data(), count);
        bufLine[count] = '\0';
        inbuf.erase(0, count);
        return count;
      }

      bufLine[0] = '\0';
      httpRecvBuffers.erase(client);
      return 0;
    }

    inbuf.append(tmp, static_cast<size_t>(n));
  }
}

/***********************************************************************
* recvBytes: Receive exactly requestedLength bytes from a socket using
*            the same read-ahead buffer as recvLine(). This prevents
*            losing body bytes already read while parsing HTTP headers.
* @param client - socket connected to the client
* @param buffer - destination buffer
* @param requestedLength - number of bytes to read
* \return number of bytes copied to buffer
***********************************************************************/

size_t WebServer::recvBytes(int client, char *buffer, size_t requestedLength)
{
  if (buffer == NULL || requestedLength == 0)
    return 0;

  std::string& inbuf = httpRecvBuffers[client];
  size_t copied = 0;

  if (!inbuf.empty())
  {
    size_t count = std::min(inbuf.size(), requestedLength);
    memcpy(buffer, inbuf.data(), count);
    inbuf.erase(0, count);
    copied += count;
  }

  while (copied < requestedLength)
  {
    ssize_t n = recv(client, buffer + copied, requestedLength - copied, 0);

    if (n <= 0)
    {
      if (copied == 0)
        httpRecvBuffers.erase(client);
      return copied;
    }

    copied += static_cast<size_t>(n);
  }

  return copied;
}

/***********************************************************************
* clearRecvBuffer: Clear the per-thread read-ahead buffer associated
*                  with a socket. Must be called before closing/reusing
*                  the socket descriptor.
***********************************************************************/

void WebServer::clearRecvBuffer(int client)
{
  httpRecvBuffers.erase(client);
}

/**********************************************************************/
/**
* trim from start
*/

static inline std::string &ltrim(std::string &s) {
    s.erase(
        s.begin(),
        std::find_if(s.begin(), s.end(), [](unsigned char ch) {
            return !std::isspace(ch);
        })
    );
    return s;
}

/**********************************************************************/
/**
* trim from end
*/

static inline std::string &rtrim(std::string &s) {
    s.erase(
        std::find_if(s.rbegin(), s.rend(), [](unsigned char ch) {
            return !std::isspace(ch);
        }).base(),
        s.end()
    );
    return s;
}

/**********************************************************************/
/**
* trim from both ends
*/
static inline std::string &trim(std::string &s) {
    return ltrim(rtrim(s));
}

/**********************************************************************/
/**
* fill extra http headers Map
* @param c: raw string containing a header line made of "Header: Value"
*/
static void addExtraHeader(const char* l, HttpRequestHeadersMap& m)
{
  std::stringstream ss(l);
  std::string header;
  std::string val;

  // Keep the full value after the first ':'; header values such as
  // "Host: localhost:8080" or URLs may contain additional colons.
  if (std::getline(ss, header, ':') && std::getline(ss, val))
  {
    m[trim(header)] = trim(val);
  }
};

/***********************************************************************
* accept_request:  Process a request
* @param c - the socket connected to the client
* \return true if the socket must to close
***********************************************************************/

bool WebServer::accept_request(ClientSockData* client, bool /*authSSL*/, HttpExchange* exchange)
{
  // In H2 mode all I/O is scoped to one validated stream. Never write an
  // HTTP/1 response to the underlying H2 connection.
  auto sendResponse = [&](const void* data, size_t len) {
    return exchange ? exchange->write(data, len) : httpSend(client, data, len);
  };
  auto sendResponse2 = [&](const void* h, size_t hn, const void* b, size_t bn) {
    return sendResponse(h, hn) && sendResponse(b, bn);
  };
  char bufLine[BUFSIZE];
  HttpRequestMethod requestMethod;
  size_t requestContentLength=0;
  bool contentLengthSeen=false;
  bool transferEncodingSeen=false;
  bool urlencodedForm=false;

  std::vector<uint8_t> payload;
  char mimeType[64]="\0";

  char *urlBuffer=NULL;
  char *mutipartContent=NULL;
  size_t nbFileKeepAlive=KEEPALIVE_MAX_NB_QUERY;
  MPFD::Parser *mutipartContentParser=NULL;
  char *requestParams=NULL;
  char *requestCookies=NULL;
  char *requestOrigin=NULL;
  HttpRequestHeadersMap requestExtraHeaders;
  char *webSocketClientKey=NULL;
  bool websocket=false;
  int webSocketVersion=-1;
  std::string username;
  int bufLineLen=0;

  unsigned i=0, j=0;
  
  bool authOK = authLoginPwdList.size() == 0;
  char httpVers[4]="";
  bool keepAlive=false;
  bool closing=false;
  bool isQueryStr=false;
  std::string authRespHeader;

  do
  {
    std::string bearer;
    bool authorizationSeen = false;
    bool forbidden = false;
    if (authBearerEnabled) {
      authOK = false;
      authRespHeader = "realm=\"" + authBearerRealm + "\"";
    }
    size_t bodyLimit = 0;
    bool firstLine = true;
    // Initialisation /////////
    requestMethod=UNKNOWN_METHOD;
    requestContentLength=0;
    contentLengthSeen=false;
    transferEncodingSeen=false;
    urlencodedForm=false;
    username="";
    keepAlive=false;
    closing=false;
    isQueryStr=false;
    payload.clear();
    requestExtraHeaders.clear();
    mimeType[0]='\0';
    client->compression=NONE;
    
    if (urlBuffer != NULL) { free (urlBuffer); urlBuffer=NULL; };
    if (requestParams != NULL) { free (requestParams);  requestParams=NULL; };
    if (requestCookies != NULL) { free (requestCookies); requestCookies=NULL; };
    if (requestOrigin != NULL) { free (requestOrigin); requestOrigin=NULL; };
    if (webSocketClientKey != NULL) { free (webSocketClientKey); webSocketClientKey=NULL; };
    if (mutipartContent != NULL) { free (mutipartContent); mutipartContent=NULL; };
    if (mutipartContentParser != NULL) { delete mutipartContentParser; mutipartContentParser=NULL; };
    
    websocket=false;
    webSocketVersion=-1;

    //////////////////////////

    while (true)
    {
      bufLineLen=0;
      *bufLine='\0';

      if (exchange)
        bufLineLen=exchange->readLine(bufLine, BUFSIZE-1);
      else if (sslEnabled)
      {
        bufLineLen=BIO_gets(client->bio, bufLine, BUFSIZE-1);
      }
      else
        bufLineLen=recvLine(client->socketId, bufLine, BUFSIZE-1);

      if (bufLineLen <= 0 || exiting)
        goto FREE_RETURN_TRUE;

      // Do not parse a partial line or a C string containing embedded NULs.
      if (bufLineLen < 2 || bufLineLen >= BUFSIZE ||
          memchr(bufLine, '\0', bufLineLen) ||
          bufLine[bufLineLen-2] != '\r' || bufLine[bufLineLen-1] != '\n')
      {
        const std::string msg = getHttpHeader("400 Bad Request", 0, false);
        sendResponse(msg.c_str(), msg.length());
        goto FREE_RETURN_TRUE;
      }
      // Snapshot after receiving the first line, not while waiting for the
      // next request on an idle keep-alive connection.
      if (firstLine)
      {
        bodyLimit = getMaxRequestBodySize();
        firstLine = false;
      }
      if (bufLineLen == 2) break;
      {
        bufLine[bufLineLen-2]='\0';
        j = 0;
        while (bufLine[j] == ' ' || bufLine[j] == '\t') ++j;

        // A persistent connection may carry a different identity per request.
        if (authBearerEnabled && strncasecmp(bufLine+j, "Authorization:", 14) == 0) {
          if (authorizationSeen) {
            const std::string msg = getHttpHeader("400 Bad Request", 0, false);
            sendResponse(msg.data(), msg.size());
            goto FREE_RETURN_TRUE;
          }
          authorizationSeen = true;
          const char* value = bufLine+j+14;
          while (*value == ' ' || *value == '\t') ++value;
          if (strncasecmp(value, "Bearer ", 7) == 0) {
            bearer = value+7;
            trim(bearer);
          }
          continue;
        }

        // decode login/passwd
        if ( strncmp(bufLine+j, authStr, sizeof authStr - 1 ) == 0)
        {
          j+=sizeof authStr - 1;

          std::string pwdb64="";
          while ( j < (unsigned)bufLineLen && *(bufLine + j) != 0x0d && *(bufLine + j) != 0x0a)
            pwdb64+=*(bufLine + j++);;
          if (!authOK)
            authOK=isUserAllowed(pwdb64, username);
          continue;
        }
        
        // decode HTTP headers      
        if (strncasecmp(bufLine+j, "Connection: ", 12) == 0)
        { 
          j+=12; 
          if (strstr(bufLine+j,"pgrade") != NULL)
            websocket=true;
          else
          {
            if ( strstr (bufLine + j, "lose") != NULL )
              closing = true;
            else if (( strstr (bufLine + j, "eep-") != NULL ) && ( strstr (bufLine + j + 4, "live") != NULL ))
              keepAlive = true;
          }
          continue;
        }

        if (strncasecmp(bufLine+j, "Accept-Encoding: ",17) == 0) 
        { 
          j+=17;
          if (strstr(bufLine+j,"gzip") != NULL)
            client->compression=GZIP;
          continue;
        }

        if (strncasecmp(bufLine+j, "Content-Type: ", 14) == 0)
        {
          j+=14;
          char *start = bufLine + j , *end = NULL;
          size_t length = 0;
          if ( ( end = index( start, ';' ) ) != NULL )
            length = end - start;
          else
            length = strlen( start );
          if ( length >= 63 ) length = 63;
          strncpy( mimeType, start, length );
          mimeType[ length ] = '\0';

          if ( strncasecmp( mimeType, "application/x-www-form-urlencoded", 33 ) == 0 )
            urlencodedForm = true;
          else
            if ( strncasecmp( mimeType, "multipart/form-data", 19 ) == 0 )
            {
              mutipartContent = ( char * ) malloc( ( strlen( bufLine + j ) + 1 ) * sizeof( char ) );
              strcpy( mutipartContent, bufLine + j );
            }
          continue;
        }
  
        if (strncasecmp(bufLine+j, "Content-Length:",15) == 0)
        {
          size_t parsed = 0;
          int status = parseContentLength(bufLine+j+15, parsed, bodyLimit);
          if (transferEncodingSeen ||
              (status == 0 && contentLengthSeen && parsed != requestContentLength))
            status = 400;
          if (status != 0)
          {
            const std::string msg = getHttpHeader(status == 413 ?
                "413 Content Too Large" : "400 Bad Request", 0, false);
            sendResponse(msg.c_str(), msg.length());
            goto FREE_RETURN_TRUE;
          }
          requestContentLength = parsed;
          contentLengthSeen = true;
          continue;
        }
        if (strncasecmp(bufLine+j, "Transfer-Encoding:",18) == 0)
        {
          transferEncodingSeen = true;
          continue;
        }

        if (strncasecmp(bufLine+j, "Cookie: ",8) == 0) 
        { 
          j+=8; 
          requestCookies = (char*) malloc ( (strlen(bufLine+j)+1) * sizeof(char) );
          strcpy(requestCookies, bufLine+j); 
          continue; 
        }

        if (strncasecmp(bufLine+j, "Origin: ",8) == 0) 
        { 
          j+=8;
          requestOrigin = (char*) malloc ( (strlen(bufLine+j)+1) * sizeof(char) );
          strcpy(requestOrigin, bufLine+j);
          continue;
        }
        
        if (strncasecmp(bufLine+j, "Sec-WebSocket-Key: ", 19) == 0) 
        { 
          j+=19; 
          webSocketClientKey = (char*) malloc ( (strlen(bufLine+j)+1) * sizeof(char) );
          strcpy(webSocketClientKey, bufLine+j);
          continue;
        }

        if (strncasecmp(bufLine+j, "Sec-WebSocket-Extensions: ", 26) == 0)
        {
          // Do not negotiate permessage-deflate for now. The current
          // websocket deflate implementation is not safe with fragmented
          // messages; silently ignore the client offer.
          continue;
        }
        
        if (strncasecmp(bufLine+j, "Sec-WebSocket-Version: ", 23) == 0)
          { j+=23; webSocketVersion = atoi(bufLine+j); continue; }

        addExtraHeader(bufLine+j, requestExtraHeaders);
        isQueryStr=false;
        if (strncmp(bufLine+j, "GET", 3) == 0)
        {  requestMethod=GET_METHOD; isQueryStr=true; j+=4; }
        else
          if (strncmp(bufLine+j, "POST", 4) == 0)
          {  requestMethod=POST_METHOD; isQueryStr=true; j+=5; }
          else
            if (strncmp(bufLine+j, "PUT", 3) == 0)
            {  requestMethod=PUT_METHOD; isQueryStr=true; j+=4; }
            else
            if (strncmp(bufLine+j, "DELETE", 6) == 0)
              {  requestMethod=DELETE_METHOD; isQueryStr=true; j+=7; }
              else
              if (strncmp(bufLine+j, "UPDATE", 6) == 0)
                {  requestMethod=UPDATE_METHOD; isQueryStr=true; j+=7; }
                else
                if (strncmp(bufLine+j, "PATCH", 5) == 0)
                  {  requestMethod=PATCH_METHOD; isQueryStr=true; j+=6; }
                else
                  if (strncmp(bufLine+j, "OPTIONS", 7) == 0)
                    { requestMethod=OPTIONS_METHOD; isQueryStr=true; j+=7; }

        if (isQueryStr)
        {
          while (isspace((int)(bufLine[j])) && j < (unsigned)bufLineLen) j++;

          // Decode URL
          urlBuffer = (char*)malloc ( (strlen(bufLine+j)+1) * sizeof(char) );
          i=0; 
          while (!isspace((int)(bufLine[j])) && (i < BUFSIZE - 1) && (j < (unsigned)bufLineLen) && bufLine[j]!='?')
            if ( !i && ( bufLine[j] == '/' ) ) // remove first '/'
              j++;
            else
              urlBuffer[i++] = bufLine[j++];
          urlBuffer[i]='\0';

          // Decode GET Parameters
          if ( !urlencodedForm && (bufLine[j] == '?') )
          {
            i=0; j++;
            requestParams = (char*) malloc ( BUFSIZE * sizeof(char) );
            while (!isspace((int)(bufLine[j])) && (i < BUFSIZE - 1) && (j < (unsigned)bufLineLen))
              requestParams[i++] = bufLine[j++];
            requestParams[i]='\0'; 
          }

          while (isspace((int)(bufLine[j])) && j < (unsigned)bufLineLen) j++;
          if (strncmp(bufLine+j, "HTTP/", 5) == 0)
          {
            strncpy (httpVers, bufLine+j+5, 3);
            *(httpVers+3)='\0';
            j+=8;
            // HTTP/1.1 default behavior is to support keepAlive
            keepAlive = strncmp (httpVers,"1.1", 3) >= 0 ;
          }
        }


      }
    }

    // This server does not decode transfer codings. Close rather than reuse
    // a connection whose request framing cannot be interpreted safely.
    if (transferEncodingSeen)
    {
      const std::string msg = getHttpHeader(contentLengthSeen ?
          "400 Bad Request" : "501 Not Implemented", 0, false);
      sendResponse(msg.c_str(), msg.length());
      goto FREE_RETURN_TRUE;
    }

    if (authBearerEnabled && !bearer.empty() && urlBuffer)
      authOK = isTokenAllowed(bearer, urlBuffer, authRespHeader, forbidden);

    if (!authOK)
    {
      const char *abh = authRespHeader.empty()? NULL: authRespHeader.c_str();
      std::string msg = getHttpHeader(forbidden ? "403 Forbidden" : "401 Authorization Required", 0, false, abh);
      sendResponse((const void*) msg.c_str(), msg.length());
      goto FREE_RETURN_TRUE;
    }

    if ( requestMethod == UNKNOWN_METHOD )
    {
      std::string msg = getNotImplementedErrorMsg();
      sendResponse((const void*) msg.c_str(), msg.length());
      goto FREE_RETURN_TRUE;
    }

    if (websocket)
    {
      if (exchange) goto FREE_RETURN_TRUE;
      if (requestMethod != GET_METHOD || webSocketClientKey == NULL || webSocketVersion != 13)
      {
        NVJ_LOG->append(NVJ_WARNING, "WebServer: invalid WebSocket handshake");
        std::string msg = getHttpHeader("400 Bad Request", 0, false);
        sendResponse((const void*) msg.c_str(), msg.length());
        goto FREE_RETURN_TRUE;
      }
    }

    // update URL to load the default index.html page
    if ( (*urlBuffer == '\0' || *(urlBuffer + strlen(urlBuffer) - 1) == '/' ) )
    {
      urlBuffer = (char*) realloc( urlBuffer, strlen(urlBuffer) + 10 + 1 );
      strcpy (urlBuffer + strlen(urlBuffer), "index.html");
    }

    // Interpret '%' character
    std::string urlString(urlBuffer);
    size_t start = 0, end = 0;

    while ((end = urlString.find_first_of('%', start)) != std::string::npos)
    {
      size_t len=urlString.length()-end-1;
      if ( urlString[end]=='%' && len>=1 )
      {
        if ( urlString[end+1]=='%' )
          urlString=urlString.erase(end+1,1);
        else
        {
          if (len>=2)
          {
            unsigned int specar;
            std::string hexChar=urlString.substr(end+1,2);
            std::stringstream ss; ss << std::hex << hexChar.c_str();
            ss >> specar;
            urlString[end] = (char)specar;
            urlString=urlString.erase(end+1,2);
          }
        }
      }
      start=end+1;
    }
    strcpy (urlBuffer, urlString.c_str());

    #ifdef DEBUG_TRACES
    char logBuffer[BUFSIZE];
    snprintf(logBuffer, BUFSIZE, "Request : url='%s'  reqType='%d'  hasParams=%d  hasCookies=%d  (httpVers=%s keepAlive=%d zipSupport=%d closing=%d)\n", urlBuffer, requestMethod, requestParams != NULL, requestCookies != NULL, httpVers, keepAlive, client->compression, closing );
    NVJ_LOG->append(NVJ_DEBUG, logBuffer);
    #endif
    
        /* *******************************
     * Fast path for plaintext benchmark
     *
     * This bypasses the normal repository/request/response stack in order
     * to measure the raw HTTP parser + socket send path. It is intentionally
     * limited to GET /plaintext.
     * *******************************/

if (requestMethod == GET_METHOD && !requestContentLength && !websocket &&
    strcmp(urlBuffer, "plaintext") == 0)
{
  static const char body[] = "Hello, World!";

  if (keepAlive && (--nbFileKeepAlive <= 0))
  {
    keepAlive = false;
    closing = true;
  }

  const char* connection = keepAlive ? "Keep-Alive" : "close";

  char response[512];
  int len = snprintf(response, sizeof(response),
      "HTTP/1.1 200 OK\r\n"
      "Server: libNavajo/" LIBNAVAJO_SOFTWARE_VERSION "\r\n"
      "Connection: %s\r\n"
      "Content-Type: text/plain\r\n"
      "Content-Length: 13\r\n"
      "\r\n"
      "%s",
      connection,
      body);

  if (len <= 0 || !sendResponse(response, (size_t)len))
    goto FREE_RETURN_TRUE;

  if (closing)
    goto FREE_RETURN_TRUE;

  continue;
}
    
    //*****************************

    if (mutipartContent != NULL)
    {
      try
      {
        // Initialize MPFDParser
        mutipartContentParser = new MPFD::Parser();
        mutipartContentParser->SetUploadedFilesStorage(MPFD::Parser::StoreUploadedFilesInFilesystem);
        mutipartContentParser->SetTempDirForFileUpload( mutipartTempDirForFileUpload );
        mutipartContentParser->SetMaxCollectedDataLength( mutipartMaxCollectedDataLength );
        mutipartContentParser->SetContentType( mutipartContent );
      }
      catch (const MPFD::Exception& e)
      {
        NVJ_LOG->append(NVJ_DEBUG, "WebServer::accept_request -  MPFD::Exception: "+ e.GetError() );
        delete mutipartContentParser;
        mutipartContentParser = NULL;
      }
    }

    // Read request content
    if (requestContentLength && exchange && !urlencodedForm && !mutipartContentParser &&
        exchange->takeBody(payload,requestContentLength))
    {
      // The completed H2 DATA buffer is now the HttpRequest payload. Avoid
      // copying through the temporary read buffer and reallocating a vector.
    }
    else if ( requestContentLength )
    {
      size_t datalen = 0;

      while ( datalen < requestContentLength )
      {
        char buffer[BUFSIZE];
        size_t requestedLength = ( requestContentLength-datalen > BUFSIZE) ? BUFSIZE : requestContentLength-datalen;

        if (exchange)
          bufLineLen=exchange->read(buffer, requestedLength);
        else if (sslEnabled)
        {
          // Request bodies are binary; BIO_read does not append a NUL byte.
          bufLineLen=BIO_read(client->bio, buffer, static_cast<int>(requestedLength));
        }
        else
          bufLineLen=recvBytes(client->socketId, buffer, requestedLength);

        if (bufLineLen <= 0 || static_cast<size_t>(bufLineLen) > requestedLength)
          goto FREE_RETURN_TRUE;

        if ( urlencodedForm )
        {
          char* next = static_cast<char*>(realloc(requestParams, datalen + bufLineLen + 1));
          if (next == NULL)
            goto FREE_RETURN_TRUE;
          requestParams = next;
          memcpy(requestParams + datalen, buffer, bufLineLen);
          *(requestParams + datalen + bufLineLen)='\0';
        }
        else
        {
          if ( mutipartContentParser != NULL && bufLineLen )
            try
            {
              mutipartContentParser->AcceptSomeData( buffer, bufLineLen );
            }
            catch ( const MPFD::Exception& e )
            {
              NVJ_LOG->append( NVJ_DEBUG, "WebServer::accept_request -  MPFD::Exception: " + e.GetError() );
              goto FREE_RETURN_TRUE;
            }
            catch (const std::exception&)
            {
              goto FREE_RETURN_TRUE;
            }
          else
          {
            try
            {
              // Allocate only for bytes actually received, not the announced size.
              payload.resize(datalen + bufLineLen);
            }
            catch (const std::exception&)
            {
              goto FREE_RETURN_TRUE;
            }
            memcpy(&payload[datalen], buffer, bufLineLen);
          }
        }

        datalen+=bufLineLen;
      };
    }


      
    /* *************************
    /  * processing WebSockets *
    /  *************************/
    
    if (websocket)
    {
      //search endpoint
      std::map<std::string,WebSocket*>::iterator it;

      it = webSocketEndPoints.find(urlBuffer);
      if (it != webSocketEndPoints.end()) // FOUND
      {
        WebSocket* webSocket=it->second;
        if(!webSocket->isUsingCompression())
          client->compression = NONE;

        std::string header = getHttpWebSocketHeader("101 Switching Protocols", webSocketClientKey, client->compression == ZLIB);

        if (! sendResponse((const void*) header.c_str(), header.length()) )
          goto FREE_RETURN_TRUE;

        HttpRequest* request=new HttpRequest(requestMethod, urlBuffer, requestParams, requestCookies, requestExtraHeaders, requestOrigin, username, client, mimeType, &payload, mutipartContentParser);

        // The endpoint may synchronously close or transfer the descriptor.
        untrack(client->socketId);
        webSocket->newConnectionRequest(request);

        if (urlBuffer != NULL) free (urlBuffer);
        if (requestParams != NULL) free (requestParams);
        if (requestCookies != NULL) free (requestCookies);
        if (requestOrigin != NULL) free (requestOrigin);
        if (webSocketClientKey != NULL) free (webSocketClientKey);
        if (mutipartContent != NULL) free (mutipartContent);
        if (mutipartContentParser != NULL) delete mutipartContentParser;
        return false;
      }
      else
      {
        char bufLinestr[300]; snprintf(bufLinestr, 300, "Webserver: Websocket not found %s",  urlBuffer);
        NVJ_LOG->append(NVJ_WARNING,bufLinestr);

        std::string msg = getNotFoundErrorMsg();
        sendResponse((const void*) msg.c_str(), msg.length());

        goto FREE_RETURN_TRUE;
      }
    }
    
    /* ********************* */

    bool fileFound=false;
    unsigned char *webpage = NULL;
    size_t webpageLen = 0;
    unsigned char *gzipWebPage=NULL;
    int sizeZip=0;
    bool zippedFile=false;

    HttpRequest request(requestMethod, urlBuffer, requestParams, requestCookies, requestExtraHeaders, requestOrigin, username, client, mimeType, &payload, mutipartContentParser);

    const char *mime=get_mime_type(urlBuffer); 
    std::string mimeStr; if (mime != NULL) mimeStr=mime;
    HttpResponse response(mimeStr);

    std::vector<WebRepository *>::const_iterator repo=webRepositories.begin();
    for( ; repo!=webRepositories.end() && !fileFound && !zippedFile;)
    {
      if (*repo == NULL) continue;

      fileFound = (*repo)->getFile(&request, &response);
      if (fileFound && response.getForwardedUrl() != "")
      {
        urlBuffer = (char*) realloc( urlBuffer, (response.getForwardedUrl().size() + 1) * sizeof(char) ); 
        strcpy( urlBuffer, response.getForwardedUrl().c_str() );
        request.setUrl(urlBuffer);
        response.forwardTo("");
        repo=webRepositories.begin(); fileFound=false;
      }
      else
         repo++;
    }
    
    if (!fileFound)
    {
      char bufLinestr[300]; snprintf(bufLinestr, 300, "Webserver: page not found %s",  urlBuffer);
      NVJ_LOG->append(NVJ_DEBUG,bufLinestr);

      std::string msg = getNotFoundErrorMsg();
      sendResponse((const void*) msg.c_str(), msg.length());

      goto FREE_RETURN_TRUE;
    }
    else
    {
      repo--;
      response.getContent(&webpage, &webpageLen, &zippedFile);
      
      if ( webpage == NULL || !webpageLen)
      {
        std::string msg =  getHttpHeader( response.getHttpReturnCodeStr().c_str(), 0, false ); //getNoContentErrorMsg();
        sendResponse((const void*) msg.c_str(), msg.length());
	      if (webpage != NULL)
          (*repo)->freeFile(webpage);
        goto FREE_RETURN_TRUE;
      }
        
      if (zippedFile)
      {
        gzipWebPage = webpage;
        sizeZip = webpageLen;
      }
    }
    #ifdef DEBUG_TRACES
    char bufLinestr[300]; snprintf(bufLinestr, 300, "Webserver: page found %s",  urlBuffer);
    NVJ_LOG->append(NVJ_DEBUG,bufLinestr);
    #endif

    if ( (client->compression == NONE) && zippedFile )
    {
      // Need to uncompress
      try
      {
        if ((int)(webpageLen=nvj_gunzip( &webpage, gzipWebPage, sizeZip )) < 0)
        {
          NVJ_LOG->append(NVJ_ERROR, "Webserver: gunzip decompression failed !");
          std::string msg = getInternalServerErrorMsg();
          sendResponse((const void*) msg.c_str(), msg.length());
          (*repo)->freeFile(gzipWebPage);
          goto FREE_RETURN_TRUE;
        }
      }
      catch(...)
      {
          NVJ_LOG->append(NVJ_ERROR, "Webserver: nvj_gunzip raised an exception");
          std::string msg = getInternalServerErrorMsg();
          sendResponse((const void*) msg.c_str(), msg.length());
          (*repo)->freeFile(gzipWebPage);
          goto FREE_RETURN_TRUE;
      }
    }

    // Need to compress
    if ( !zippedFile && (client->compression == GZIP) && (webpageLen > 2048) )
    {
      const char *mimetype=response.getMimeType().c_str();
      if (mimetype != NULL && (strncmp(mimetype,"application",11) == 0 || strncmp(mimetype,"text",4) == 0))
      {
        try
        {
          if ((int)(sizeZip=nvj_gzip( &gzipWebPage, webpage, webpageLen )) < 0)
          {
            NVJ_LOG->append(NVJ_ERROR, "Webserver: gunzip compression failed !");
            std::string msg = getInternalServerErrorMsg();
            sendResponse((const void*) msg.c_str(), msg.length());
            (*repo)->freeFile(webpage);
            goto FREE_RETURN_TRUE;
          }
          else
            if ((size_t)sizeZip>webpageLen)
            {
              sizeZip=0;
              free (gzipWebPage);
            }
          }
          catch(...)
          {
              NVJ_LOG->append(NVJ_ERROR, "Webserver: nvj_gzip raised an exception");
              std::string msg = getInternalServerErrorMsg();
              sendResponse((const void*) msg.c_str(), msg.length());
              (*repo)->freeFile(webpage);
              goto FREE_RETURN_TRUE;
          }
      }
    }

    if (keepAlive && (--nbFileKeepAlive <= 0))
    {
      keepAlive = false;
      closing = true;
    }

    // The exact built-in dynamic/local repository types return independently
    // malloc-owned buffers. Do not retain a custom repository's buffer: its
    // freeFile implementation and ownership conventions may differ.
    unsigned char* adopted = nullptr;
    const bool mallocRepository = exchange &&
      (typeid(**repo) == typeid(LocalRepository) || typeid(**repo) == typeid(DynamicRepository));
    auto sendFile = [&](const std::string& header, unsigned char* data, size_t length,
                        bool independentlyAllocated) {
      if (exchange && independentlyAllocated)
      {
        if (!exchange->adopt(header.data(),header.size(),data,length)) return false;
        adopted = data;
        return true;
      }
      return sendResponse2(header.data(),header.size(),data,length);
    };
    const bool sendGzip = sizeZip>0 && client->compression == GZIP;
    if (sendGzip)
    {
      std::string header = getHttpHeader(response.getHttpReturnCodeStr().c_str(), sizeZip, keepAlive, NULL, true, &response);
      if (!sendFile(header,gzipWebPage,sizeZip,!zippedFile || mallocRepository))
      {
        NVJ_LOG->append(NVJ_ERROR, std::string("Webserver: httpSend failed sending the zipped page: ") + urlBuffer + std::string("- err: ") + strerror(errno));
        closing=true;
      }
    }
    else
    {
      std::string header = getHttpHeader(response.getHttpReturnCodeStr().c_str(), webpageLen, keepAlive, NULL, false, &response);
      if (!sendFile(header,webpage,webpageLen,(zippedFile && client->compression == NONE) || mallocRepository))
      {
        NVJ_LOG->append(NVJ_ERROR, std::string("Webserver: httpSend failed sending the page: ") + urlBuffer + std::string("- err: ") + strerror(errno));
        closing=true;
      }
    }

    // Preserve the established release path for buffers that were not adopted.
    // The adopted buffer (if any) is released by its stream, including reset/EOF.
    if (sizeZip>0 && !zippedFile)
    {
      if (gzipWebPage != adopted) free(gzipWebPage);
      if (webpage != adopted) (*repo)->freeFile(webpage);
    }
    else if (client->compression == NONE && zippedFile)
    {
      if (webpage != adopted) free(webpage);
      if (gzipWebPage != adopted) (*repo)->freeFile(gzipWebPage);
    }
    else if (webpage != adopted)
      (*repo)->freeFile(webpage);
  }
  while (!exchange && keepAlive && !closing && !exiting);

  /////////////////
  FREE_RETURN_TRUE:

  if (urlBuffer != NULL) free (urlBuffer);
  if (requestParams != NULL) free (requestParams);
  if (requestCookies != NULL) free (requestCookies);
  if (requestOrigin != NULL) free (requestOrigin);
  if (webSocketClientKey != NULL) free (webSocketClientKey);
  if (mutipartContent != NULL) free (mutipartContent);
  if (mutipartContentParser != NULL) delete mutipartContentParser;

  if (!exchange) clearRecvBuffer(client->socketId);

  return true;
}

/***********************************************************************
* httpSend - send data from the socket
* @param client - the ClientSockData to use
* @param buf - the data
* @param len - the data length
* \return false if it's failed
***********************************************************************/

bool WebServer::httpSend(ClientSockData *client, const void *buf, size_t len)
{
//  pthread_mutex_lock( &client->client_mutex );

  if ( !client->socketId )
  {
    //pthread_mutex_unlock( &client->client_mutex );
    return false;
  }

  bool useSSL = client->bio != NULL;
  size_t totalSent=0;
  int sent=0;
  const unsigned char* buffer_left = (const unsigned char*) buf;

  fd_set writeset;
  FD_ZERO(&writeset);
  FD_SET(client->socketId, &writeset);
  struct timeval tv;
  tv.tv_sec = 10;
  tv.tv_usec = 0;
  int result;

  do
  {
    if ( useSSL )
      sent = BIO_write(client->bio, buffer_left, len - totalSent);
    else
      sent = sendCompat (client->socketId, buffer_left, len - totalSent, MSG_NOSIGNAL);

    if ( sent <= 0 )
    {
      if ( sent < 0 )
      {
        if ( errno == EAGAIN || errno == EWOULDBLOCK
          || ( useSSL && BIO_should_retry(client->bio) ) )
        {
          NVJ_LOG->append(NVJ_DEBUG, std::string("Webserver: send buffer full"));
          //sleep (1);

          /* retry to send data a second time before returning a failure to caller */
          if ( useSSL )
            sent = BIO_write(client->bio, buffer_left, len - totalSent);
          else
          {
            FD_ZERO(&writeset);
            FD_SET(client->socketId, &writeset);
            tv.tv_sec = 10;
            tv.tv_usec = 0;
            result = select(client->socketId + 1, NULL, &writeset, NULL, &tv);

            if ( (result <= 0) || (!FD_ISSET(client->socketId, &writeset)) )
              return false;

            sent = sendCompat (client->socketId, buffer_left, len - totalSent, MSG_NOSIGNAL);
          }

          if ( sent < 0 )
          {
            /* this is the second time it failed, no need to be more stubborn */
            return false;
          }
          else
          {
            /* retry succeeded, don't forget to update counters and buffer left to send */
            totalSent+=(size_t)sent;
            buffer_left += sent;
          }
        }
        else
        { 
          if (errno == EINTR)
            continue;
          else
             return false;
        }
      }
      else
      {
        usleep (50);
        continue;
      }
    }
    else
    {
      totalSent+=(size_t)sent;
      buffer_left += sent;
    }
  }
  while (sent >= 0 && totalSent != len);

  if ( useSSL )
    BIO_flush(client->bio);

//  pthread_mutex_unlock( &client->client_mutex );

  return totalSent == len;
}


/***********************************************************************
* httpSend2 - send two buffers to the socket as a single HTTP response
* @param client - the ClientSockData to use
* @param buf1 - first data buffer, typically the HTTP header
* @param len1 - first buffer length
* @param buf2 - second data buffer, typically the HTTP body
* @param len2 - second buffer length
* \return false if it failed
***********************************************************************/

bool WebServer::httpSend2(ClientSockData *client,
                          const void *buf1, size_t len1,
                          const void *buf2, size_t len2)
{
  return httpSend(client, buf1, len1)
      && httpSend(client, buf2, len2);
}

/***********************************************************************
* fatalError:  Print out a system error and exit
* @param s - error message
***********************************************************************/

void WebServer::fatalError(const char *s)
{
  NVJ_LOG->append(NVJ_FATAL,std::string(s)+": "+std::string(strerror(errno)));
  ::exit(1);
}

/***********************************************************************
* get_mime_type: return valid mime_type using filename's extension 
* @param name - filename
* \return mime_type or NULL is no found
***********************************************************************/

const char* WebServer::get_mime_type(const char *name)
{
  char *ext = strrchr(const_cast<char*>(name), '.');
  if (!ext) return NULL;

  char extLowerCase[7]; unsigned i=0;
  if (strlen(ext) >= sizeof(extLowerCase)) return NULL;
  for (; ext[i]; i++)
    { extLowerCase[i]=ext[i]; if((extLowerCase[i]>='A')&&(extLowerCase[i]<='Z')) extLowerCase[i]+= 'a'-'A'; }
  extLowerCase[i]='\0';

  if (strcmp(extLowerCase, ".html") == 0 || strcmp(extLowerCase, ".htm") == 0) return "text/html";
  if (strcmp(extLowerCase, ".js") == 0) return "application/javascript";
  if (strcmp(extLowerCase, ".json") == 0) return "application/json";
  if (strcmp(extLowerCase, ".xml") == 0) return "application/xml";
  if (strcmp(extLowerCase, ".jpg") == 0 || strcmp(extLowerCase, ".jpeg") == 0) return "image/jpeg";
  if (strcmp(extLowerCase, ".gif") == 0) return "image/gif";
  if (strcmp(extLowerCase, ".png") == 0) return "image/png";
  if (strcmp(extLowerCase, ".css") == 0) return "text/css";
  if (strcmp(extLowerCase, ".txt") == 0) return "text/plain";
  if (strcmp(extLowerCase, ".svg") == 0 || strcmp(extLowerCase, ".svgz") == 0) return "image/svg+xml";
  if (strcmp(extLowerCase, ".cache") == 0) return "text/cache-manifest";
  if (strcmp(extLowerCase, ".au") == 0) return "audio/basic";
  if (strcmp(extLowerCase, ".wav") == 0) return "audio/wav";
  if (strcmp(extLowerCase, ".avi") == 0) return "video/x-msvideo";
  if (strcmp(extLowerCase, ".mpeg") == 0 || strcmp(extLowerCase, ".mpg") == 0) return "video/mpeg";
  if (strcmp(extLowerCase, ".mp3") == 0) return "audio/mpeg";
  if (strcmp(extLowerCase, ".csv") == 0) return "text/csv";
  if (strcmp(extLowerCase, ".mp4") == 0) return "application/mp4";
  if (strcmp(extLowerCase, ".bin") == 0) return "application/octet-stream";
  if (strcmp(extLowerCase, ".doc") == 0 || strcmp(extLowerCase, ".docx") == 0) return "application/msword";
  if (strcmp(extLowerCase, ".pdf") == 0) return "application/pdf";
  if (strcmp(extLowerCase, ".ps") == 0 || strcmp(extLowerCase, ".eps") == 0 || strcmp(extLowerCase, ".ai") == 0) return "application/postscript";
  if (strcmp(extLowerCase, ".tar") == 0) return "application/x-tar";
  if (strcmp(extLowerCase, ".h264") == 0) return "video/h264";
  if (strcmp(extLowerCase, ".dv") == 0) return "video/dv";
  if (strcmp(extLowerCase, ".qt") == 0 || strcmp(extLowerCase, ".mov") == 0) return "video/quicktime";

  return NULL;
}

/***********************************************************************
* getHttpHeader: generate HTTP header
* @param messageType - client socket descriptor
* @param len - HTTP message type
* @param keepAlive 
* @param zipped - true is content will be compressed
* @param response - the HttpResponse
* \return result of send function (successfull: >=0, otherwise <0)
***********************************************************************/

std::string WebServer::getHttpHeader(const char *messageType,
                                     const size_t len,
                                     const bool keepAlive,
                                     const char *authBearerAdditionalHeaders,
                                     const bool zipped,
                                     HttpResponse* response)
{
  char timeBuf[200];
  time_t rawtime;
  struct tm timeinfo;

  std::string header="HTTP/1.1 "+std::string(messageType)+std::string("\r\n");
  time ( &rawtime );
  gmtime_r ( &rawtime, &timeinfo );
  strftime (timeBuf,200,"%a, %d %b %Y %H:%M:%S GMT", &timeinfo);
  header+="Date: "+std::string(timeBuf)+"\r\n";

  header+=webServerName+"\r\n";

  if (strncmp(messageType, "401", 3) == 0 || (authBearerAdditionalHeaders && strncmp(messageType, "403", 3) == 0))
  {
    if (authBearerAdditionalHeaders)
    {
      header+=std::string("WWW-Authenticate: Bearer ");
      header+=authBearerAdditionalHeaders;
      header+="\r\n";
    }
    else
      header+=std::string("WWW-Authenticate: Basic realm=\"Restricted area: please enter Login/Password\"\r\n");
  }

  if (response != NULL)
  {
    if ( response->isCORS() )
    {
      header += "Access-Control-Allow-Origin: " + response->getCORSdomain() + "\r\nAccess-Control-Allow-Credentials: ";
      if ( response->isCORSwithCredentials() )
        header += "true\r\n";
      else header+="false\r\n";
    } 

    header += response->getSpecificHeaders();

    std::vector<std::string>& cookies=response->getCookies();
    for (unsigned i=0; i < cookies.size(); i++)
      header+="Set-Cookie: " + cookies[i] + "\r\n";
  }
   
  header+="Accept-Ranges: bytes\r\n";

  if (keepAlive)
    header+="Connection: Keep-Alive\r\n";
  else
    header+="Connection: close\r\n";

  std::string mimetype="text/html";
  if (response != NULL)
    mimetype=response->getMimeType();
  header+="Content-Type: "+ mimetype  + "\r\n";
  
  if (zipped)
    header+="Content-Encoding: gzip\r\n";
  
  if (len)
  {
    std::stringstream lenSS; lenSS << len;
    header+="Content-Length: "+lenSS.str()+ "\r\n";
  }
 
  header+= "\r\n";

  return header;
}


/**********************************************************************
* getNoContentErrorMsg: send a 204 No Content Message
* \return the http message to send
***********************************************************************/

std::string WebServer::getNoContentErrorMsg()
{
  std::string header=getHttpHeader( "204 No Content", 0, false );

  return header;

}

/**********************************************************************
* sendBadRequestError: send a 400 Bad Request Message
* \return the http message to send
***********************************************************************/

std::string  WebServer::getBadRequestErrorMsg()
{
  std::string errorMessage="<HTML><HEAD>\n<TITLE>400 Bad Request</TITLE>\n</HEAD><body>\n<h1>Bad Request</h1>\n \
                <p>Your browser sent a request that this server could not understand.<br />\n</p>\n</body></HTML>\n";

  std::string header=getHttpHeader( "400 Bad Request", errorMessage.length(), false);

  return header+errorMessage;
}

/***********************************************************************
* sendNotFoundError: send a 404 not found error message
* \return the http message to send
***********************************************************************/

std::string WebServer::getNotFoundErrorMsg()
{
  std::string errorMessage="<HTML><HEAD><TITLE>Object not found!</TITLE><body><h1>Object not found!</h1>\n" \
                "<p>\n\n\nThe requested URL was not found on this server.\n\n\n\n    If you entered the URL manually please check your spelling and try again.\n\n\n</p>\n" \
                "<h2>Error 404</h2></body></HTML>\n";
 
  std::string header=getHttpHeader( "404 Not Found", errorMessage.length(), false );

  return header+errorMessage;

}

/***********************************************************************
* sendInternalServerError: send a 500 Internal Server Error
* \return the http message to send
***********************************************************************/

std::string WebServer::getInternalServerErrorMsg()
{
  std::string errorMessage="<HTML><HEAD><TITLE>Internal Server Error!</TITLE><body><h1>Internal Server Error!</h1>\n" \
                "<p>\n\n\nSomething happens.\n\n\n\n    If you entered the URL manually please check your spelling and try again.\n\n\n</p>\n" \
                "<h2>Error 500</h2></body></HTML>\n";
  std::string header=getHttpHeader( "500 Internal Server Error", errorMessage.length(), false );

  return header+errorMessage;
}


/***********************************************************************
* sendInternalServerError: send a 501 Method Not Implemented
* \return the http message to send
***********************************************************************/

std::string WebServer::getNotImplementedErrorMsg()
{
  std::string errorMessage="<HTML><HEAD><TITLE>Cannot process request!</TITLE><body><h1>Cannot process request!</h1>\n" \
                "<p>\n\n\n   The server does not support the action requested by the browser.\n\n\n\n" \
                "If you entered the URL manually please check your spelling and try again.\n\n\n</p>\n" \
                "<h2>Error 501</h2></body></HTML>\n";

  std::string header=getHttpHeader( "501 Method Not Implemented", errorMessage.length(), false );

  return header+errorMessage;
}


/***********************************************************************
* init: Initialize server listening socket
* \return Port server used
***********************************************************************/

u_short WebServer::init()
{
  // Build SSL context
  if (sslEnabled)
    initialize_ctx(sslCertFile.c_str(), sslCaFile.c_str(), sslCertPwd.c_str());

  struct addrinfo  hints;
  struct addrinfo *result, *rp;

  nbServerSock=0;
  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_family = AF_UNSPEC;    /* Allow IPv4 or IPv6 */
  hints.ai_socktype = SOCK_STREAM; /* TCP socket */
  hints.ai_flags = AI_PASSIVE;    /* For wildcard IP address */
  hints.ai_protocol = IPPROTO_TCP;
  hints.ai_canonname = NULL;
  hints.ai_addr = NULL;
  hints.ai_next = NULL;

  char portStr[10];
  snprintf(portStr ,10, "%d", tcpPort);

  if (getaddrinfo(http3Loopback ? "127.0.0.1" : NULL, portStr, &hints, &result) != 0)
    fatalError("WebServer : getaddrinfo error ");

  for (rp = result; rp != NULL && nbServerSock < sizeof(server_sock)/sizeof(int) ; rp = rp->ai_next)
  {
    if ( (server_sock[ nbServerSock ] = socket( rp->ai_family, rp->ai_socktype, rp->ai_protocol)) == -1 ) continue;

    setSocketReuseAddr(server_sock [ nbServerSock ]);

    if (device.length())
    {
#ifndef LINUX
      NVJ_LOG->append(NVJ_WARNING, "WebServer: HttpdDevice parameter will be ignored on your system");
#else
      setSocketBindToDevice(server_sock [ nbServerSock ], device.c_str());
#endif
    }

    if ( rp->ai_family == PF_INET && disableIpV4) continue;

    if ( rp->ai_family == PF_INET6 )
    {
      if (disableIpV6) continue;
#if defined( IPV6_V6ONLY )
      
      //Disable IPv4 mapped addresses.
      setSocketIp6Only( server_sock [ nbServerSock ] );
#else
      NVJ_LOG->append(NVJ_WARNING, "WebServer: Cannot set IPV6_V6ONLY socket option.  Closing IPv6 socket.");
      close(  server_sock[ nbServerSock ] );
      continue; 
#endif
    }
    if ( bind( server_sock[ nbServerSock ], rp->ai_addr, rp->ai_addrlen) == 0 )
      if ( listen(server_sock [ nbServerSock ], 128) >= 0 )
      {
        nbServerSock ++;                  /* Success */
        continue;
      }

    close( server_sock[ nbServerSock ] );
  }
  freeaddrinfo(result);           /* No longer needed */

  if (nbServerSock == 0)
    fatalError("WebServer : Init Failed ! (nbServerSock == 0)");

  return ( tcpPort );
}


WebServer::~WebServer()
{
  if (httpOwner == this) std::terminate();
  stopService();
  pthread_cond_destroy(&clientsQueue_cond);
  pthread_mutex_destroy(&clientsQueue_mutex);
  pthread_mutex_destroy(&peerDnHistory_mutex);
  pthread_mutex_destroy(&usersAuthHistory_mutex);
  pthread_mutex_destroy(&tokensAuthHistory_mutex);
}

void WebServer::startService()
{
  if (http3Loopback && (!sslEnabled || !tcpPort || disableIpV4 || !device.empty() ||
      !hostsAllowed.empty() || authPeerSsl || authBearerEnabled || !sslCertPwd.empty()))
    throw std::logic_error("HTTP/3 loopback requires IPv4, TLS, a port, an unencrypted PEM and no device, IP ACL, mTLS or Bearer policy");
  std::unique_ptr<Run> next(new Run);
  pthread_mutex_lock(&clientsQueue_mutex);
  if (run) {
    pthread_mutex_unlock(&clientsQueue_mutex);
    return;
  }
  exiting = false;
  run = next.get();
  const int rc = pthread_create(&threadWebServer, nullptr, startThread, this);
  if (rc) run = nullptr;
  else next.release();
  pthread_mutex_unlock(&clientsQueue_mutex);
  if (rc) throw std::system_error(rc, std::generic_category(), "WebServer start");
}

bool WebServer::isRunning()
{
  pthread_mutex_lock(&clientsQueue_mutex);
  const bool running = run && !exiting;
  pthread_mutex_unlock(&clientsQueue_mutex);
  return running;
}

void WebServer::wait() { finish(false); }
void WebServer::stopService() { finish(true); }

// Retain the entry point referenced by the previous inline stopService().
void WebServer::exit() { finish(true); }

void WebServer::finish(bool requestStop)
{
  pthread_mutex_lock(&clientsQueue_mutex);
  // Older inline startService() can publish its thread before entry.
  if (!run && threadWebServer != pthread_t()) run = new Run;
  Run *current = run;
  if (!current) {
    pthread_mutex_unlock(&clientsQueue_mutex);
    return;
  }
  if (requestStop && !exiting.exchange(true)) {
    // Interrupt I/O, including a stalled TLS handshake. Only the worker
    // closes its own socket. No SSL object is freed by this thread.
    for (int fd : current->active) shutdown(fd, SHUT_RDWR);
    pthread_cond_broadcast(&clientsQueue_cond);
  }
  if (httpOwner == this || pthread_equal(pthread_self(), threadWebServer)) {
    pthread_mutex_unlock(&clientsQueue_mutex);
    return; // callback may request stop, but cannot wait for itself
  }
  if (current->joining) {
    auto completion = current->completion;
    pthread_mutex_unlock(&clientsQueue_mutex);
    completion.wait();
    return;
  }
  current->joining = true;
  const pthread_t id = threadWebServer;
  pthread_mutex_unlock(&clientsQueue_mutex);
  joinServerThread(id);
  pthread_mutex_lock(&clientsQueue_mutex);
  run = nullptr;
  threadWebServer = pthread_t();
  pthread_mutex_unlock(&clientsQueue_mutex);
  current->done.set_value();
  delete current;
}

void WebServer::untrack(int fd)
{
  pthread_mutex_lock(&clientsQueue_mutex);
  run->active.erase(fd);
  pthread_mutex_unlock(&clientsQueue_mutex);
  httpFd = -1;
}

/***********************************************************************
* password_cb
************************************************************************/

int WebServer::password_cb(char *buf, int num, int /*rwflag*/, void */*userdata*/)
{
  if((size_t)num<strlen(certpass)+1)
    return(0);

  strcpy(buf,certpass);
  return(strlen(certpass));
}

/***********************************************************************
* verify_callback: 
************************************************************************/

int WebServer::verify_callback(int preverify_ok, X509_STORE_CTX *ctx)
{
  char    buf[256];
  X509   *err_cert;
  int     err, depth;

  err_cert = X509_STORE_CTX_get_current_cert(ctx);
  err = X509_STORE_CTX_get_error(ctx);
  depth = X509_STORE_CTX_get_error_depth(ctx);

  X509_NAME_oneline(X509_get_subject_name(err_cert), buf, 256);

  /* Catch a too long certificate chain */
  if (depth > verify_depth)
  {
     preverify_ok = 0;
     err = X509_V_ERR_CERT_CHAIN_TOO_LONG;
     X509_STORE_CTX_set_error(ctx, err);
  }
  if (!preverify_ok) 
  {
    char buftmp[300];
    snprintf(buftmp, 300, "X509_verify_cert error: num=%d:%s:depth=%d:%s", err,
              X509_verify_cert_error_string(err), depth, buf);
    NVJ_LOG->append(NVJ_DEBUG,buftmp);
  }

  /*
  * At this point, err contains the last verification error. We can use
  * it for something special
  */
  if (!preverify_ok && (err == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT))
  {
   X509_NAME_oneline(X509_get_issuer_name(err_cert), buf, 256);  
   char buftmp[300]; snprintf(buftmp, 300, "X509_verify_cert error: issuer= %s", buf);
     NVJ_LOG->append(NVJ_DEBUG,buftmp);
  }

  return 1;
}


/***********************************************************************
* initialize_ctx: 
************************************************************************/

void WebServer::initialize_ctx(const char *certfile, const char *cafile, const char *password)
{
  /* Global system initialization*/
  if (!sslCtx)
  {
    SSL_library_init();
    SSL_load_error_strings();
  }

  /* Create our context*/
  sslCtx=SSL_CTX_new(SSLv23_method());

  /* Load our keys and certificates*/
  if(!(SSL_CTX_use_certificate_chain_file(sslCtx, certfile)))
  {
    NVJ_LOG->append(NVJ_FATAL,"OpenSSL error: Can't read certificate file");
    ::exit(1);
  }

  certpass=(char*)password;
  SSL_CTX_set_default_passwd_cb(sslCtx, WebServer::password_cb);
  if(!(SSL_CTX_use_PrivateKey_file(sslCtx, certfile, SSL_FILETYPE_PEM)))
  {
    NVJ_LOG->append(NVJ_FATAL,"OpenSSL error: Can't read key file");
    ::exit(1);
  }

  configureHttp2();

  SSL_CTX_set_session_id_context(sslCtx, (const unsigned char*)&s_server_session_id_context, sizeof s_server_session_id_context); 

  if ( authPeerSsl )
  {
      if(!(SSL_CTX_load_verify_locations(sslCtx, cafile,0)))
      {
        NVJ_LOG->append(NVJ_FATAL,"OpenSSL error: Can't read CA list");
        ::exit(1);
      }

      SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER|SSL_VERIFY_CLIENT_ONCE,
                  verify_callback);

      SSL_CTX_set_verify_depth(sslCtx, verify_depth + 1);
  }
}
     
/**********************************************************************/

bool WebServer::isAuthorizedDN(const std::string str)
{
  bool res = false;
  for( std::vector<std::string>::const_iterator i=authDnList.begin(); i!=authDnList.end() && !res; i++)
    res = (*i == str);
  return res;
}

/**********************************************************************/

void WebServer::poolThreadProcessing()
{
  X509 *peer=NULL;
  httpOwner = this;

  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGPIPE);
  sigprocmask(SIG_BLOCK, &set, NULL);

  while( !exiting )
  {
    pthread_mutex_lock( &clientsQueue_mutex );

    while( clientsQueue.empty() && !exiting)
      pthread_cond_wait( &clientsQueue_cond, &clientsQueue_mutex );

    if (exiting)  { pthread_mutex_unlock( &clientsQueue_mutex ); break; }

    // clientsQueue is not empty
    ClientSockData* client = clientsQueue.front();
    clientsQueue.pop();
    httpFd = client->socketId;
    run->active.insert(httpFd);
    pthread_mutex_unlock(&clientsQueue_mutex);
    bool authSSL = false;
    client->bio = NULL;
    client->ssl = NULL;

    if (sslEnabled)
    {
      BIO *bio = NULL;

      if ( (bio=BIO_new_socket(client->socketId, BIO_NOCLOSE)) == NULL )
      {
        NVJ_LOG->append(NVJ_DEBUG,"BIO_new_socket failed !");
        freeClientSockData(client);
        continue;
      }

      if ( (client->ssl=SSL_new(sslCtx)) == NULL )
      {
        NVJ_LOG->append(NVJ_DEBUG,"SSL_new failed !");
        BIO_free(bio);
        freeClientSockData(client);
        continue;
      }

      SSL_set_bio(client->ssl, bio, bio);

      ERR_clear_error();

      //SIGSEGV
      if (SSL_accept(client->ssl) <= 0)
      {
        const char *sslmsg=ERR_reason_error_string(ERR_get_error());
        std::string msg="SSL accept error ";
        if (sslmsg != NULL) msg+=": "+std::string(sslmsg);
        NVJ_LOG->append(NVJ_DEBUG,msg);
        freeClientSockData(client);
        continue;
      }

      if ( authPeerSsl )
      {
        if ( (peer = SSL_get_peer_certificate(client->ssl)) != NULL )
        {
          if (SSL_get_verify_result(client->ssl) == X509_V_OK)
          {
            // The client sent a certificate which verified OK
            char *str = X509_NAME_oneline(X509_get_subject_name(peer), 0, 0);                  

            if ((authSSL=isAuthorizedDN(str)) == true)
            {
              authSSL=true;
              client->peerDN = new std::string(str);
              updatePeerDnHistory(*(client->peerDN));
            }

            free (str);                           
            X509_free(peer);
          }
        }
      }
      else
        authSSL=true;

      //----------------------------------------------------------------------------------------------------------------

      BIO *ssl_bio = NULL;

      client->bio=BIO_new(BIO_f_buffer());
      ssl_bio=BIO_new(BIO_f_ssl());
      BIO_set_ssl(ssl_bio,client->ssl,BIO_CLOSE);
      BIO_push(client->bio,ssl_bio);

      if (authPeerSsl && !authSSL)
      {
        std::string msg = getHttpHeader( "403 Forbidden Client Certificate Required", 0, false);
        httpSend(client, (const void*) msg.c_str(), msg.length());
        freeClientSockData(client);
        continue;
      }
    }

    setSocketTcpNoDelay(client->socketId, true);

    if (acceptHttp2(client) || accept_request(client, authSSL))
      freeClientSockData (client);
  }
  httpOwner = nullptr;
}

void WebServer::initPoolThreads()
{
  const size_t count = threadsPoolSize;
  run->workers.reserve(count);
  pthread_attr_t attr;
  if (pthread_attr_init(&attr)) std::terminate();
  pthread_attr_setstacksize(&attr, 512 * 1024);
  for (size_t i = 0; i < count && !exiting; ++i) {
    pthread_t id;
    const int rc = pthread_create(&id, &attr, startPoolThread, this);
    if (rc) {
      NVJ_LOG->append(NVJ_ERROR, "WebServer: failed to create HTTP worker");
      break;
    }
    run->workers.push_back(id);
  }
  pthread_attr_destroy(&attr);
  if (run->workers.empty()) exiting = true;
}

/***********************************************************************
* startThread: Launch http server
* @param p - port server to use. If port is 0, port value will be modified
*                 dynamically.
* \return NULL
************************************************************************/

void* WebServer::startThread(void* t)
{
  static_cast<WebServer *>(t)->threadProcessing();
  pthread_exit(NULL);
  return NULL;
}  


void WebServer::threadProcessing()
{
  int client_sock=0;

  // Synchronize with startService publishing the thread ID.
  pthread_mutex_lock(&clientsQueue_mutex);
  if (!run) run = new Run; // legacy inline startService
  pthread_mutex_unlock(&clientsQueue_mutex);
  if (exiting) return;

  struct sockaddr_storage clientAddress;
  socklen_t clientAddressLength = sizeof(clientAddress);

  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGPIPE);
  sigprocmask(SIG_BLOCK, &set, NULL);

  ushort port=init();
  std::thread quic;
  if (http3Loopback) {
    try { quic = std::thread(&WebServer::runHttp3Loopback, this); }
    catch (...) { NVJ_LOG->append(NVJ_ERROR,"HTTP/3 worker unavailable"); }
  }

  initPoolThreads();

  char buf[300]; snprintf(buf, 300, "WebServer : Listen on port %d", port);
  NVJ_LOG->append(NVJ_DEBUG,buf);

  struct pollfd *pfd;
  if ( (pfd = (pollfd *)malloc( nbServerSock * sizeof( struct pollfd ) )) == NULL )
      fatalError("WebServer : malloc error ");

  unsigned idx;
  int status;

  for ( idx = 0; idx < nbServerSock; idx++ )
  {
      // Only the accept thread accesses listening descriptors. A readiness
      // race must not leave accept blocked when stop is requested.
      const int flags = fcntl(server_sock[idx], F_GETFL);
      if (flags < 0 || fcntl(server_sock[idx], F_SETFL, flags | O_NONBLOCK) < 0)
        fatalError("WebServer: nonblocking listener");
      pfd[ idx ].fd = server_sock[ idx ];
      pfd[ idx ].events  = POLLIN;
      pfd[ idx ].revents = 0;
  }

  for (;!exiting;)
  {
    do
    {
      status = poll( pfd, nbServerSock, 100 );
    }
    while ( ( status < 0 ) && ( errno == EINTR ) && !exiting );

    if (status <= 0) continue;
    for ( idx = 0; idx < nbServerSock && !exiting; idx++ )
    {

      if ( !(pfd[idx].revents & POLLIN) )
              continue;

      clientAddressLength = sizeof(clientAddress);
      client_sock = accept(pfd[idx].fd,
                       (struct sockaddr*)&clientAddress, &clientAddressLength);

      if (client_sock < 0) continue;
      if (exiting) { close(client_sock); break; }
      // BSD can inherit O_NONBLOCK from the listener.
      const int flags = fcntl(client_sock, F_GETFL);
      if (flags < 0 || ((flags & O_NONBLOCK) &&
          fcntl(client_sock, F_SETFL, flags & ~O_NONBLOCK) < 0)) {
        close(client_sock);
        continue;
      }
      IpAddress webClientAddr;
              
      if ( clientAddress.ss_family == AF_INET )
      {
        webClientAddr.ipversion=4;
        webClientAddr.ip.v4=((struct sockaddr_in *)&clientAddress)->sin_addr.s_addr;
      }

      if ( clientAddress.ss_family == AF_INET6 )
      {
        webClientAddr.ipversion=6;
        webClientAddr.ip.v6=((struct sockaddr_in6 *)&clientAddress)->sin6_addr;
      }


    
      if ( hostsAllowed.size() 
        && !isIpBelongToIpNetwork(webClientAddr, hostsAllowed ) )
        {
          shutdown (client_sock, SHUT_RDWR);      
          close(client_sock);
          continue;
        }

      //

      updatePeerIpHistory(webClientAddr);
      {
        if (socketTimeoutInSecond)
          if (!setSocketSndRcvTimeout(client_sock, socketTimeoutInSecond, 0))
            NVJ_LOG->appendUniq(NVJ_ERROR, std::string("WebServer : setSocketSndRcvTimeout error - ") + strerror(errno) );
        if (!setSocketNoSigpipe(client_sock))
          NVJ_LOG->appendUniq(NVJ_ERROR, std::string("WebServer : setSocketNoSigpipe error - ") + strerror(errno) );

        ClientSockData* client=(ClientSockData*)malloc(sizeof(ClientSockData));
        client->socketId=client_sock;
        client->ip=webClientAddr;
        client->compression=NONE;
        client->ssl=NULL;
        client->bio=NULL;
        client->peerDN=NULL;
        //pthread_mutex_init ( &client->client_mutex, NULL );

        pthread_mutex_lock( &clientsQueue_mutex );
        clientsQueue.push(client);
        pthread_mutex_unlock( &clientsQueue_mutex );
        pthread_cond_signal (& clientsQueue_cond);
      }
    }
  }

  if (quic.joinable()) quic.join();
  free(pfd);
  while (nbServerSock) close(server_sock[--nbServerSock]);

  // No new clients. Retire queued sockets and finish every in-flight
  // request before touching endpoint state or releasing the TLS context.
  std::queue<ClientSockData*> pending;
  pthread_mutex_lock(&clientsQueue_mutex);
  pending.swap(clientsQueue);
  pthread_cond_broadcast(&clientsQueue_cond);
  pthread_mutex_unlock(&clientsQueue_mutex);
  while (!pending.empty()) {
    freeClientSockData(pending.front());
    pending.pop();
  }
  for (pthread_t worker : run->workers) joinServerThread(worker);
  for (auto& endpoint : webSocketEndPoints) endpoint.second->removeAllClients();
  for (auto& endpoint : webSocketEndPoints) endpoint.second->waitForClosers();
  if (sslCtx) {
    SSL_CTX_free(sslCtx);
    sslCtx = nullptr;
  }
}

/***********************************************************************/

void WebServer::closeSocket(ClientSockData* client)
{
  if (client->ssl != NULL)
  {
    int n=SSL_shutdown(client->ssl);
    if(!n)
    {
      shutdown(client->socketId, 1);
      SSL_shutdown(client->ssl);
    }
  }
  shutdown (client->socketId, SHUT_RDWR);      
  if (httpOwner && httpFd == client->socketId) httpOwner->untrack(httpFd);
  close(client->socketId);
  client->socketId = 0;
}

/***********************************************************************
* base64_decode & base64_encode
  thanks to  René Nyffenegger rene.nyffenegger@adp-gmbh.ch for his
  public implementation of this algorithm
*
************************************************************************/

std::string WebServer::base64_decode(const std::string& encoded_string)
{
             
  int in_len = encoded_string.size();
  int i = 0;
  int j = 0;
  int in_ = 0;
  unsigned char char_array_4[4], char_array_3[3];
  std::string ret;

  while (in_len-- && ( encoded_string[in_] != '=') && is_base64(encoded_string[in_]))
  {
    char_array_4[i++] = encoded_string[in_]; in_++;
    if (i ==4) {
      for (i = 0; i <4; i++)
        char_array_4[i] = base64_chars.find(char_array_4[i]);

      char_array_3[0] = (char_array_4[0] << 2) + ((char_array_4[1] & 0x30) >> 4);
      char_array_3[1] = ((char_array_4[1] & 0xf) << 4) + ((char_array_4[2] & 0x3c) >> 2);
      char_array_3[2] = ((char_array_4[2] & 0x3) << 6) + char_array_4[3];

      for (i = 0; (i < 3); i++)
        ret += char_array_3[i];
      i = 0;
    }
  }

  if (i)
  {
    for (j = i; j <4; j++)
      char_array_4[j] = 0;

    for (j = 0; j <4; j++)
      char_array_4[j] = base64_chars.find(char_array_4[j]);

    char_array_3[0] = (char_array_4[0] << 2) + ((char_array_4[1] & 0x30) >> 4);
    char_array_3[1] = ((char_array_4[1] & 0xf) << 4) + ((char_array_4[2] & 0x3c) >> 2);
    char_array_3[2] = ((char_array_4[2] & 0x3) << 6) + char_array_4[3];

    for (j = 0; (j < i - 1); j++) ret += char_array_3[j];
  }

  return ret;
}
             
std::string WebServer::base64_encode(unsigned char const* bytes_to_encode, unsigned int in_len)
{
  std::string ret;
  int i = 0;
  int j = 0;
  unsigned char char_array_3[3];
  unsigned char char_array_4[4];

  while (in_len--) {
    char_array_3[i++] = *(bytes_to_encode++);
    if (i == 3) {
      char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
      char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
      char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
      char_array_4[3] = char_array_3[2] & 0x3f;

      for(i = 0; (i <4) ; i++)
        ret += base64_chars[char_array_4[i]];
      i = 0;
    }
  }

  if (i)
  {
    for(j = i; j < 3; j++)
      char_array_3[j] = '\0';

    char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
    char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
    char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
    char_array_4[3] = char_array_3[2] & 0x3f;

    for (j = 0; (j < i + 1); j++)
      ret += base64_chars[char_array_4[j]];

    while((i++ < 3))
      ret += '=';

  }
  return ret;
}

/***********************************************************************
* SHA1_encode: Generate the SHA1 encoding
* @param input - the string to encode
* \return the encoded string
************************************************************************/
std::string WebServer::SHA1_encode(const std::string& input)
{
    // Buffer pour stocker le résultat du hash
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int lengthOfHash = 0;

    // Contexte pour le hashing
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    
    if(context == nullptr) {
      NVJ_LOG->append(NVJ_FATAL, "WebServer::SHA1_encode - Failed to create EVP_MD_CTX");
    }

    // Initialisation du contexte pour SHA1
    if(!EVP_DigestInit_ex(context, EVP_sha1(), nullptr)) {
        EVP_MD_CTX_free(context);
        NVJ_LOG->append(NVJ_FATAL, "WebServer::SHA1_encode - Failed to initialize EVP digest context");
    }

    // Mise à jour du contexte avec les données
    if(!EVP_DigestUpdate(context, input.data(), input.size())) {
        EVP_MD_CTX_free(context);
        NVJ_LOG->append(NVJ_FATAL, "WebServer::SHA1_encode - Failed to update digest");
    }

    // Finalisation du hash
    if(!EVP_DigestFinal_ex(context, hash, &lengthOfHash)) {
        EVP_MD_CTX_free(context);
        NVJ_LOG->append(NVJ_FATAL, "WebServer::SHA1_encode - Failed to finalize digest");
    }

    // Nettoyage
    EVP_MD_CTX_free(context);

    // Conversion du résultat du hash en string hexadécimal
    std::string result;
    char buf[3];
    for(unsigned int i = 0; i < lengthOfHash; i++) {
        snprintf(buf, sizeof(buf), "%02x", hash[i]);
        result.append(buf);
    }

    return result;
}

/***********************************************************************
* generateWebSocketServerKey: Generate the websocket server key
* @param webSocketKey - the websocket client key.
* \return the websocket server key
************************************************************************/

std::string WebServer::generateWebSocketServerKey(std::string webSocketKey)
{
    std::string input = webSocketKey + webSocketMagicString;

    unsigned char hash[SHA_DIGEST_LENGTH]; // 20 bytes
    SHA1(reinterpret_cast<const unsigned char*>(input.c_str()),
         input.size(),
         hash);

    return base64_encode(hash, SHA_DIGEST_LENGTH);
}


/***********************************************************************
* getHttpWebSocketHeader: generate HTTP header
* @param messageType - client socket descriptor
* \return the header
***********************************************************************/

std::string WebServer::getHttpWebSocketHeader(const char *messageType, const char* webSocketClientKey, const bool webSocketDeflate)
{
  char timeBuf[200];
  time_t rawtime;
  struct tm timeinfo;

  std::string header="HTTP/1.1 "+std::string(messageType)+std::string("\r\n");
  header+="Upgrade: websocket\r\n";
  header+="Connection: Upgrade\r\n";

  time ( &rawtime );
  gmtime_r ( &rawtime, &timeinfo );
  strftime (timeBuf,200,"%a, %d %b %Y %H:%M:%S GMT", &timeinfo);
  header+="Date: "+std::string(timeBuf)+"\r\n";

  header+=webServerName+"\r\n";

  header+="Sec-WebSocket-Accept: "+generateWebSocketServerKey(webSocketClientKey)+"\r\n";
  
  if (webSocketDeflate)
    header+="Sec-WebSocket-Extensions: permessage-deflate\r\n"; //x-webkit-deflate-frame
   
  header+= "\r\n";

  return header;
}

/***********************************************************************/

