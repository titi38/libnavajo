//********************************************************
/**
 * @file  nvjSocket.h
 *
 * @brief posix socket's facilities
 *
 * @author T.Descombes (thierry.descombes@gmail.com)
 *
 * @version 1
 * @date 19/02/16
 */
//********************************************************

#ifndef NVJSOCKET_H_
#define NVJSOCKET_H_

#include <string.h>

#ifdef WIN32

#define usleep(n) Sleep(n/1000>=1 ? n/1000 : 1)

#define snprintf _snprintf_s
#define vsnprintf _vsnprintf
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define close closesocket
#define SHUT_RDWR SD_BOTH
#define ushort USHORT
#define poll(x,y,z) WSAPoll((x),(y),(z))
#define setsockoptCompat(a,b,c,d,e)        setsockopt(a,b,c,(const char *)d,(int)e)
#define sendCompat(f,b,l,o)         send((f),(const char *)(b),(int)(l),(o))


#else

#include <sys/socket.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <strings.h>
#include <netdb.h>
#include <sys/poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/// Adapt socket option arguments to the platform.
#define setsockoptCompat setsockopt
/// Adapt send arguments to the platform.
#define sendCompat send
#endif


/***********************************************************************
* setSocketIp6Only:  restricted socket able to send and receive IPv6 packets only
* @param socket   - socket descriptor
* @param v6only  - IP6 socket only : true by default
* \return true is successful, otherwise false
***********************************************************************/

/// Restrict an IPv6 listener to IPv6 traffic.
inline bool setSocketIp6Only(int socket, bool v6only = true)
{
  int set = v6only ? 1 : 0;
  return setsockoptCompat( socket, IPPROTO_IPV6, IPV6_V6ONLY, (void *) &set, sizeof(int) ) == 0;
}

/***********************************************************************
* setSocketNoSigpipe:  Disable generation of SIGPIPE for the socket
* @param socket   - socket descriptor
* @param sigpipe  - sigpipe generation: true by default
* \return true is successful, otherwise false
***********************************************************************/

/// Configure suppression of SIGPIPE where supported.
inline bool setSocketNoSigpipe(int socket, bool nosigpipe = true)
{
#if defined(SO_NOSIGPIPE)
  int set = nosigpipe ? 1 : 0;
  return setsockoptCompat( socket, SOL_SOCKET, SO_NOSIGPIPE, (void *) &set, sizeof(int) ) == 0;
#else
  (void)socket;
  (void)nosigpipe;
  return true;
#endif
}

/***********************************************************************
* setSocketReuseAddr:  Reuse the socket even if the port is busy
* @param socket   - socket descriptor
* @param reuse  - sigpipe generation: true by default
* \return true is successful, otherwise false
***********************************************************************/

/// Configure reuse of the local address.
inline bool setSocketReuseAddr(int socket, bool reuse = true)
{
  int optval = reuse ? 1 : 0;
  return setsockoptCompat( socket, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof optval ) == 0;
}

/***********************************************************************
* setSocketBindToDevice:  Bind socket to a device
* @param socket   - socket descriptor
* @param device  - the device to use
* \return true is successful, otherwise false
***********************************************************************/

/// Bind a socket to a named network interface.
inline bool setSocketBindToDevice(int socket, const char *device)
{
#if defined(SO_BINDTODEVICE)
  return setsockopt( socket, SOL_SOCKET, SO_BINDTODEVICE, device, strlen(device) ) == 0;
#else
  return true;
#endif
}

/***********************************************************************
* setSocketKeepAlive:  keepAlive mode for the socket
* @param socket    - socket descriptor
* @param keepAlive - use keepAlive mode ?
* \return true is successful, otherwise false
***********************************************************************/

/// Configure TCP keepalive probes.
inline bool setSocketKeepAlive(int socket, bool keepAlive)
{
  int set = keepAlive ? 1 : 0;
  return setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, (void *)&set, sizeof(int) ) == 0;
}

/***********************************************************************
* setSocketDoLinger:  DoLinger Socket Mode
* @param socket   - socket descriptor
* @param dolinger - use dolinger mode ?
* \return true is successful, otherwise false
***********************************************************************/

/// Set the linger policy for close.
inline bool setSocketDoLinger(int socket, bool dolinger)
{
  linger value;
  value.l_onoff = dolinger != 0;
  value.l_linger = dolinger;
  return setsockopt( socket, SOL_SOCKET, SO_LINGER, (char*)&value, sizeof (linger) ) == 0;
}
/***********************************************************************
* setSocketSndRcvTimeout:  Place a timeout on the socket
* @param socket   - socket descriptor
* @param seconds  - number of seconds
* @param useconds - number of useconds
* \return true is successful, otherwise false
***********************************************************************/

/// Configure I/O timeouts in seconds and microseconds.
inline bool setSocketSndRcvTimeout(int socket, time_t seconds, long int useconds=0)
{
#ifdef WIN32
  int nTimeout = seconds * 1000 + (useconds + 999) / 1000;
  if (  (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,(const char*)&nTimeout, sizeof(int)) == 0 )
     && (setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,(const char*)&nTimeout, sizeof(int)) == 0 ))
  return true;
#else

  struct timeval tv,tv2;
  tv.tv_sec = seconds ;
  tv.tv_usec = useconds ;
  tv2.tv_sec = seconds ;
  tv2.tv_usec = useconds ;

  if (  (setsockoptCompat (socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&tv, sizeof(struct timeval)) == 0)
        && (setsockoptCompat (socket, SOL_SOCKET, SO_SNDTIMEO, (char *)&tv2, sizeof(struct timeval)) == 0))
    return true;
#endif

  return false;
}

/***********************************************************************
* setSocketTcpAckTimeout:  Place a timeout on the tcp acknowledgement
* @param socket  - socket descriptor
* @param seconds - number of seconds
* @param milliseconds - number of milliseconds
* \return true is successful, otherwise false
***********************************************************************/

/// Set the TCP acknowledgement timeout in milliseconds.
inline bool setSocketTcpAckTimeout(int socket, int seconds, int milliseconds)
{
#if defined(SOL_TCP) && defined(TCP_USER_TIMEOUT)
  int timeout = 1000 * seconds + milliseconds;  // user timeout in milliseconds [ms]
  return setsockopt (socket, SOL_TCP, TCP_USER_TIMEOUT, (char*) &timeout, sizeof (timeout)) == 0;
#else
  return false;
#endif
}

/***********************************************************************
 * setSocketTcpNoDelay:
 *
 * Enable or disable the TCP_NODELAY option on a socket.
 *
 * TCP_NODELAY controls the Nagle algorithm:
 *   - When enabled (TCP_NODELAY = 1), the Nagle algorithm is disabled,
 *     and data is sent immediately without waiting for packet aggregation.
 *   - When disabled (TCP_NODELAY = 0), the Nagle algorithm is enabled,
 *     allowing the system to coalesce small packets for efficiency.
 *
 * Disabling Nagle (enabled = true) is recommended for:
 *   - Low-latency applications
 *   - Interactive protocols (HTTP small responses, WebSocket, RPC, etc.)
 *
 * @param socket   Socket descriptor
 * @param enabled  If true, disables Nagle algorithm (TCP_NODELAY = 1)
 *                 If false, enables Nagle algorithm (TCP_NODELAY = 0)
 *
 * @return true if the operation succeeded, false otherwise
 ***********************************************************************/

/// Configure TCP_NODELAY.
inline bool setSocketTcpNoDelay(int socket, bool enabled = true)
{
    int flag = enabled ? 1 : 0;
    return setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
                      (char *)&flag, sizeof(flag)) == 0;
}

/***********************************************************************
 * setSocketNagleAlgo:
 *
 * Backward-compatible wrapper around setSocketTcpNoDelay().
 *
 * @param socket   Socket descriptor
 * @param enabled  If true, enables Nagle algorithm
 *                 If false, disables Nagle algorithm
 *
 * @return true if the operation succeeded, false otherwise
 ***********************************************************************/
/// Enable or disable Nagle buffering.
inline bool setSocketNagleAlgo(int socket, bool enabled = true)
{
    return setSocketTcpNoDelay(socket, !enabled);
}

#endif

