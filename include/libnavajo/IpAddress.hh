//********************************************************
/**
 * @file  IpAddress.hh
 *
 * @brief Ip Address (V4 and V6) class definition
 *
 * @author T.Descombes (descombes@lpsc.in2p3.fr)
 *
 * @version 1	
 * @date 19/02/15
 */
//********************************************************

#ifndef IPADDRESS_HH_
#define IPADDRESS_HH_

#include <stdexcept>
#include <errno.h>
#include <vector>
#include <string>
#include <sstream>
#include <string.h>
#include <stdint.h>


#ifdef WIN32

#include "pthread.h"
#include <winsock2.h> 
#include <Windows.h>
#include <in6addr.h>
#include <ws2tcpip.h>
#define u_int32_t uint32_t
#define u_int8_t uint8_t
#define u_int16_t uint16_t
#include "stdint.h"

#define in_addr_t DWORD
#define index(s, c) strchr((char*)s, c)
#define rindex(s, c) strrchr((char*)s, c)

#define inet_ntop(f,b,l,o)         inet_ntop(f,(PVOID)(b),l,o)

#else

#include <pthread.h>
#include <netdb.h>
#include <arpa/inet.h>

#endif


#include <stdio.h>
#include <stdlib.h>


/// Size of a binary IPv6 address in bytes.
#define INET6_ADDRLEN 	16


/***********************************************************************
 * IpAdress struct definition
 * for IPv4 and IPv6 address
 */


class IpAddress
{
  public:

  typedef union
  {
    /// IPv4 address in network byte order.
    in_addr_t v4;
    /// IPv6 address bytes.
    in6_addr v6;
  } IP;

  /// Storage selected by ipversion.
  IP ip;
  /// Address family number, or zero when unset.
  u_int8_t ipversion;

  /// Reset storage to an unspecified address.
  inline void init() { ipversion=0; memset(&ip, 0, sizeof ip); };

  IpAddress() { init(); };
  /// Copy the address and its family.
  IpAddress(const IpAddress&) = default;

  /// Construct from an IPv4 socket address.
  IpAddress(const in_addr_t &addrIPv4) { *this = addrIPv4; };
  /// Construct from IPv6 address bytes.
  IpAddress(const in6_addr &addrIPv6) { *this = addrIPv6; };

  /// Parse an IPv4 or IPv6 literal.
  IpAddress(const std::string& value)
  {
    init();
    if (value.find('\0') != std::string::npos) return;
    if (value.find(':') != std::string::npos)
    {
      struct in6_addr tmp;
      if (inet_pton(AF_INET6, value.c_str(), &tmp) == 1)
        *this = tmp;
    }
    else
    {
      struct in_addr tmp;
      if (inet_pton(AF_INET, value.c_str(), &tmp) == 1)
        *this = tmp.s_addr;
    }
  }

  /// Check whether the address has no family.
  inline bool isNull() const { return ipversion == 0; };

  /// Assign an IPv4 address in network byte order.
  inline IpAddress& operator=(const in_addr_t &addrIPv4)
  {
    // Copy first: the argument may alias our own union.
    const in_addr_t value = addrIPv4;
    memset(&ip, 0, sizeof ip);
    ip.v4 = value;
    ipversion = 4;
    return *this;
  };

  /// Assign IPv6 address bytes.
  inline IpAddress& operator=(const in6_addr &addrIPv6)
  {
    const in6_addr value = addrIPv6;
    ip.v6 = value;
    ipversion = 6;
    return *this;
  };

  /// Copy the family and address together.
  inline IpAddress& operator=(const IpAddress& i)
  {
    if (this != &i)
    {
      ip = i.ip;
      ipversion = i.ipversion;
    }
    return *this;
  };

  /// Compare family and address bytes.
  inline bool operator==(const IpAddress& A) const
  {
    if (ipversion != A.ipversion) return false;
    if (ipversion == 4) return ip.v4 == A.ip.v4;
    if (ipversion == 6)
      return memcmp(ip.v6.s6_addr, A.ip.v6.s6_addr, INET6_ADDRLEN) == 0;
    // Undefined addresses are equivalent, consistently with operator<.
    return true;
  };

  /// Order addresses for use as map keys.
  bool operator<(const IpAddress& A) const
  {
    if (ipversion != A.ipversion) return ipversion < A.ipversion;
    if (ipversion == 4) return ip.v4 < A.ip.v4;
    if (ipversion != 6) return false;

    // Preserve the historical reverse-byte IPv6 ordering (map/TopN keys).
    for (int i=INET6_ADDRLEN-1; i>=0; --i)
      if (ip.v6.s6_addr[i] != A.ip.v6.s6_addr[i])
        return ip.v6.s6_addr[i] < A.ip.v6.s6_addr[i];
    return false;
  };

  /// Check for an unset address.
  inline bool isUndef() const { return ipversion == 0; };

  /// Format the numeric address for display.
  inline std::string str() const
  {
    char ipStr[INET6_ADDRSTRLEN];
    if (ipversion == 4)
    {
      struct in_addr iplocal;
      iplocal.s_addr = ip.v4;
      if (inet_ntop(AF_INET, &iplocal, ipStr, sizeof ipStr) == NULL)
        return "ERROR !";
    }
    else if (ipversion == 6)
    {
      if (inet_ntop(AF_INET6, &ip.v6, ipStr, sizeof ipStr) == NULL)
        return "ERROR !";
    }
    else
      return ipversion == 0 ? "::" : "ERROR !"; // Preserve undefined formatting.
    return std::string(ipStr);
  };

  /// Serialize reverse resolver access.
  static pthread_mutex_t resolvIP_mutex;

  /// Write the resolved host name into a bounded buffer.
  inline bool snresolve( char *hname, const size_t maxlength) const
  {
    int   error = 0;
    if (!hname || maxlength == 0 || (ipversion != 4 && ipversion != 6))
      return false;
    struct sockaddr_in sin = {};
    struct sockaddr_in6 sin6 = {};

    pthread_mutex_lock( &resolvIP_mutex );
    
    if (ipversion == 4)
    {
      sin.sin_family=AF_INET;
      struct in_addr addr; addr.s_addr=ip.v4;
      sin.sin_addr=addr;
      error = getnameinfo((sockaddr*)&sin, sizeof sin, hname, maxlength, NULL, 0, NI_NAMEREQD);
    }
    else
    { // IPv6
      sin6.sin6_family=AF_INET6;
      sin6.sin6_addr=ip.v6;
      error = getnameinfo((sockaddr*)&sin6, sizeof sin6, hname, maxlength, NULL, 0, NI_NAMEREQD);
    }

    pthread_mutex_unlock( &resolvIP_mutex );
    
    return (!error);
  };


  /// Resolve a host and return a caller-owned address on success.
  inline static IpAddress* fromHostname(const std::string& hostname, bool preferIpv4=true)
  {
    if (hostname.empty() || hostname.find('\0') != std::string::npos) return NULL;
    struct addrinfo hints = {}, *servinfo = NULL;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(hostname.c_str(), NULL, &hints, &servinfo) != 0)
      return NULL;

    IpAddress ipv4, ipv6;
    for (struct addrinfo *p=servinfo; p; p=p->ai_next)
    {
      if (!p->ai_addr) continue;
      if (p->ai_family == AF_INET && p->ai_addrlen >= sizeof(sockaddr_in) && ipv4.isNull())
        ipv4 = reinterpret_cast<const sockaddr_in*>(p->ai_addr)->sin_addr.s_addr;
      else if (p->ai_family == AF_INET6 && p->ai_addrlen >= sizeof(sockaddr_in6) && ipv6.isNull())
        ipv6 = reinterpret_cast<const sockaddr_in6*>(p->ai_addr)->sin6_addr;
    }
    freeaddrinfo(servinfo);

    // Preference is not a requirement: fall back to the available family.
    if (preferIpv4 && !ipv4.isNull()) return new IpAddress(ipv4);
    if (!ipv6.isNull()) return new IpAddress(ipv6);
    if (!ipv4.isNull()) return new IpAddress(ipv4);
    return NULL;
  }

  /// Parse a numeric address, returning a caller-owned result or null.
  inline static IpAddress* fromString(const std::string& value)
  {
    const IpAddress address(value);
    return address.isNull() ? NULL : new IpAddress(address);
  }

};

/***********************************************************************
 * IpNetwork struct definition
 */

class IpNetwork
{
  public:

    /// Network address.
    IpAddress addr;
    /// Prefix length in bits.
    u_int8_t mask;

    IpNetwork() : addr(), mask(0) { };
    /// Construct a single-host network.
    IpNetwork(const IpAddress &A) : addr(A), mask(A.ipversion == 4 ? 32 : A.ipversion == 6 ? 128 : 0) { };
    /// Construct a network with the specified prefix length.
    IpNetwork(const IpAddress &a,const u_int8_t &m) : addr(a), mask(m) { };

    /// Check address family and prefix length.
    inline bool isValid() const
    {
      return (addr.ipversion == 4 && mask <= 32) ||
             (addr.ipversion == 6 && mask <= 128);
    }

  private:
    // The returned mask is in network byte order, like ip.v4.
    // Only called for validated IPv4 prefix lengths.
    static inline u_int32_t v4Mask(unsigned prefix)
    {
      return htonl(prefix == 0 ? 0u : (uint32_t(0xffffffffu) << (32u-prefix)));
    }

    static inline u_int8_t v6MaskedByte(const IpNetwork& net, unsigned i)
    {
      const unsigned first = i*8u;
      if (net.mask <= first) return 0;
      if (net.mask >= first+8u) return net.addr.ip.v6.s6_addr[i];
      return static_cast<u_int8_t>(net.addr.ip.v6.s6_addr[i] &
          (0xffu << (8u-(net.mask-first))));
    }

  public:
    /// Order networks for use in associative containers.
    inline bool operator<(const IpNetwork& A) const
    {
      if (addr.ipversion != A.addr.ipversion)
        return addr.ipversion < A.addr.ipversion;
      const bool valid = isValid(), otherValid = A.isValid();
      if (valid != otherValid) return !valid;
      if (!valid)
      {
        if (addr < A.addr) return true;
        if (A.addr < addr) return false;
        return mask < A.mask;
      }
      if (addr.ipversion == 4)
      {
        // Preserve the legacy ordering for distinct normalized IPv4 bases.
        const u_int32_t lhs = addr.ip.v4 & v4Mask(mask);
        const u_int32_t rhs = A.addr.ip.v4 & v4Mask(A.mask);
        if (lhs != rhs) return lhs < rhs;
      }
      else
      {
        // IPv6 normalized network bytes, in network order.
        for (unsigned i=0; i<INET6_ADDRLEN; ++i)
        {
          const u_int8_t lhs = v6MaskedByte(*this, i);
          const u_int8_t rhs = v6MaskedByte(A, i);
          if (lhs != rhs) return lhs < rhs;
        }
      }
      // Different prefixes at the same base are distinct network keys.
      return mask < A.mask;
    };

    /// Format the network as a CIDR string.
    inline std::string strCIDR() const
    {
      std::string netCIDR=addr.str()+"/";
      std::stringstream masklengthSs; masklengthSs << (int)mask;
      netCIDR+=masklengthSs.str();
      return netCIDR;
    };

    /**
      * Is this IP address belonging to this network?
      * @param ip is an ip address
      * @return true if it belongs to local network, false otherwise
      */    

    inline bool isInside(const IpAddress& ip) const
    {
      if (addr.ipversion != ip.ipversion) return false;
      if (addr.ipversion == 4)
      {
        if (mask > 32) return false;
        const u_int32_t netmask = v4Mask(mask);
        return ((addr.ip.v4 ^ ip.ip.v4) & netmask) == 0;
      }
      if (addr.ipversion != 6 || mask > 128) return false;

      // Compare complete prefix bytes, then at most one partial byte.
      const unsigned bytes = mask / 8u;
      const unsigned bits = mask % 8u;
      const u_int8_t *a = addr.ip.v6.s6_addr;
      const u_int8_t *b = ip.ip.v6.s6_addr;
      if (bytes && memcmp(a, b, bytes) != 0) return false;
      return bits == 0 || ((a[bytes] ^ b[bytes]) & (0xffu << (8u-bits))) == 0;
    };

    /// Parse a CIDR string into a caller-owned network or return null.
    inline static IpNetwork* fromString(const std::string& value)
    {
      if (value.find('\0') != std::string::npos) return NULL;
      const size_t found = value.find('/');
      const IpAddress address(value.substr(0, found));
      if (address.isNull()) return NULL;
      if (found == std::string::npos) return new IpNetwork(address);

      const unsigned maxPrefix = address.ipversion == 4 ? 32u : 128u;
      const std::string maskStr = value.substr(found+1);
      unsigned prefix = 0;
      if (maskStr.find('.') != std::string::npos)
      {
        if (address.ipversion != 4) return NULL;
        struct in_addr tmp;
        if (inet_pton(AF_INET, maskStr.c_str(), &tmp) != 1) return NULL;
        uint32_t netmask = ntohl(tmp.s_addr);
        // Contiguous leading ones followed by zeros, including /0 and /32.
        while (netmask & uint32_t(0x80000000u))
        {
          ++prefix;
          netmask <<= 1;
        }
        if (netmask != 0) return NULL;
      }
      else
      {
        size_t pos = 0;
        while (pos < maskStr.size() && (maskStr[pos] == ' ' || maskStr[pos] == '\t')) ++pos;
        const size_t start = pos;
        while (pos < maskStr.size() && maskStr[pos] >= '0' && maskStr[pos] <= '9')
        {
          prefix = prefix*10u + static_cast<unsigned>(maskStr[pos++]-'0');
          // Reject out-of-range values before narrowing or integer overflow.
          if (prefix > maxPrefix) return NULL;
        }
        if (pos == start) return NULL;
        while (pos < maskStr.size() && (maskStr[pos] == ' ' || maskStr[pos] == '\t' ||
               maskStr[pos] == '\n' || maskStr[pos] == '\r')) ++pos;
        if (pos != maskStr.size()) return NULL;
      }
      return new IpNetwork(address, static_cast<u_int8_t>(prefix));
    }

    /// Construct from a network literal.
    IpNetwork(const std::string& value) : addr(), mask(0)
    {
      IpNetwork *net=fromString(value);
      if (net != NULL)
      {
        *this=*net;
        delete net;
      }
    }

} ;


/**
  * Is this IP address belonging to this list of networks ?
  * @param ip is an ip address
  * @param net is a vector of IpNetwork
  * @return true if it belongs to local network, false otherwise
  */    

inline static bool isIpBelongToIpNetwork(const IpAddress& ip, const std::vector<IpNetwork>& net)
{
  bool res = false;

  for( std::vector<IpNetwork>::const_iterator i=net.begin(); i!=net.end() && !res; i++)
    res = i->isInside(ip);

  return res;
};

/***********************************************************************/

#endif
