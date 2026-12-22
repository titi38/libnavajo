// This file is distributed under GPLv3 licence
// Author: Gorelov Grigory (gorelov@grigory.info)
//
// Contacts and other info are on the WEB page:  grigory.info/MPFDParser


#ifndef _PARSER_H
#define _PARSER_H

#include "Exception.h"
#include "Field.h"
#include <iostream>
#include <map>
#include <stdlib.h>
#include <string.h>
#include <string>

namespace MPFD {

class Parser {
public:
  /// Storage policies for uploaded files.
  static const int StoreUploadedFilesInFilesystem = 1;
  /// Retain the file contents in memory.
  static const int StoreUploadedFilesInMemory = 2;


  Parser();
  ~Parser();

  /// Extract the multipart delimiter from Content-Type.
  void SetContentType( const std::string type );

  /// Feed a chunk to the bounded multipart collector.
  void AcceptSomeData( const char *data, const long length );


  /// Limit the size of the working collector in bytes.
  void SetMaxCollectedDataLength( long max );
  /// Set the directory for temporary uploads.
  void SetTempDirForFileUpload( std::string dir );
  /// Select storage for subsequent file parts.
  void SetUploadedFilesStorage( int where );

  /// Return a map of borrowed field pointers.
  std::map<std::string, Field *> GetFieldsMap();
  /// Look up a borrowed field by name or return null.
  Field *GetField( std::string Name );

private:
  int WhereToStoreUploadedFiles;

  std::map<std::string, Field *> Fields;

  std::string TempDirForFileUpload;
  int         CurrentStatus;

  // Work statuses
  static int const Status_LookingForStartingBoundary  = 1;
  static int const Status_ProcessingHeaders           = 2;
  static int const Status_ProcessingContentOfTheField = 3;

  std::string Boundary;
  std::string ProcessingFieldName;
  bool        _HeadersOfTheFieldAreProcessed;
  long        ContentLength;
  char *      DataCollector;
  long        DataCollectorLength, MaxDataCollectorLength;
  bool        FindStartingBoundaryAndTruncData();
  void        _ProcessData();
  void _ParseHeaders( std::string headers );
  bool WaitForHeadersEndAndParseThem();
  void TruncateDataCollectorFromTheBeginning( long n );
  long BoundaryPositionInDataCollector();
  bool ProcessContentOfTheField();
};
}

#endif /* _PARSER_H */
