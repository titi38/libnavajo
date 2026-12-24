// This file is distributed under GPLv3 licence
// Author: Gorelov Grigory (gorelov@grigory.info)
//
// Contacts and other info are on the WEB page:  grigory.info/MPFDParser


#ifndef _FIELD_H
#define _FIELD_H

#include "Exception.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdlib.h>
#include <string.h>

namespace MPFD {

class Field {
public:
  /// Field type identifiers for text and file parts.
  static const int TextType = 1;
  /// Binary file part.
  static const int FileType = 2;

  Field();
  virtual ~Field();

  /// Select text or file processing.
  void SetType( int type );
  /// Return the current part type.
  int GetType();

  /// Append a chunk of field data.
  void AcceptSomeData( char *data, long length );


  // File functions
  /// Select memory or temporary file storage.
  void SetUploadedFilesStorage( int where );
  /// Set the temporary upload directory.
  void SetTempDir( std::string dir );

  /// Set the submitted file name.
  void SetFileName( std::string name );
  /// Return the submitted file name.
  std::string GetFileName();

  /// Record the MIME type supplied for a file.
  void SetFileContentType( std::string type );
  /// Return the MIME type of the uploaded file.
  std::string GetFileMimeType();

  /// Borrow the in-memory file data.
  char *        GetFileContent();
  /// Return the number of file bytes held in memory.
  unsigned long GetFileContentSize();

  /// Return the path of a disk-backed temporary upload.
  std::string GetTempFileName();

  // Text field operations
  /// Return the decoded text part.
  std::string GetTextTypeContent();


private:
  unsigned long FieldContentLength;

  int WhereToStoreUploadedFiles;

  std::string TempDir, TempFile;
  std::string FileContentType, FileName;

  int           type;
  char *        FieldContent;
  std::ofstream file;
};
}
#endif /* _FIELD_H */
