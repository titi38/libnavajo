// This file is distributed under GPLv3 licence
// Author: Gorelov Grigory (gorelov@grigory.info)
//
// Contacts and other info are on the WEB page:  grigory.info/MPFDParser


#ifndef _EXCEPTION_H
#define _EXCEPTION_H

#include <errno.h>
#include <iostream>
#include <string>


namespace MPFD {

class Exception {
public:
  /// Store a multipart parsing error.
  Exception( std::string error );
  /// Copy a multipart parsing error.
  Exception( const Exception &orig );
  virtual ~Exception();

  /// Return the diagnostic message.
  std::string GetError() const;

private:
  std::string Error;
};
}

#endif /* _EXCEPTION_H */
