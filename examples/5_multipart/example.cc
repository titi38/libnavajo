//********************************************************
/**
 * @file  example.cc 
 *
 * @brief libnavajo example code.
 *
 * @author T.Descombes (descombes@lpsc.in2p3.fr)
 *
 * @version 1  
 * @date 27/01/15
 */
//********************************************************

#include <signal.h> 
#include <string.h> 
#include <sstream>
#include <iomanip>
#include <mutex>
#include <sys/stat.h>
#include <cerrno>
#include <cstdio>
#include "libnavajo/libnavajo.hh"
#include "libnavajo/LogStdOutput.hh"

#define UPLOAD_DIR "./upload"

WebServer *webServer = NULL;

LocalRepository *myUploadRepo = NULL;
// Serialize publication and listing. Dropzone can submit several files at once.
static std::mutex uploadMutex;



/***********************************************************************/

inline std::string escape_json(const std::string &s)
{
  std::ostringstream o;
  
  for (size_t i=0; i < s.length(); i++)
  {
    switch (s[i]) {
      case '"': o << "\\\""; break;
      case '\\': o << "\\\\"; break;
      case '\b': o << "\\b"; break;
      case '\f': o << "\\f"; break;
      case '\n': o << "\\n"; break;
      case '\r': o << "\\r"; break;
      case '\t': o << "\\t"; break;
      default:
        if ('\x00' <= s[i] && s[i] <= '\x1f')
        {
          o << "\\u"
          << std::hex << std::setw(4) << std::setfill('0') << (int) s[i];
        }
        else
          o << s[i];
    }
  }
  return o.str();
}

/***********************************************************************/

class MyDynamicRepository : public DynamicRepository
{

    class Uploader: public DynamicPage
    {
      bool getPage(HttpRequest* request, HttpResponse *response)
      {
        response->setMimeType("text/plain");
        if (!request->isMultipartContent()) {
          response->setHttpReturnCode(400);
          return fromString("Expected multipart/form-data", response);
        }
        // Dropzone sends one file per POST. Publish only complete copies.
        MPFD::Field *field = request->getMPFDparser()->GetField("file");
        if (!field || field->GetType() != MPFD::Field::FileType) {
          response->setHttpReturnCode(400);
          return fromString("Missing file field", response);
        }
        const std::string name = field->GetFileName();
        if (name.empty() || name == "." || name == ".." ||
            name.find_first_of("/\\") != std::string::npos ||
            name.find('\0') != std::string::npos) {
          response->setHttpReturnCode(400);
          return fromString("Invalid filename", response);
        }

        std::lock_guard<std::mutex> guard(uploadMutex);
        const std::string target = std::string(UPLOAD_DIR) + "/" + name;
        char staging[] = UPLOAD_DIR "/.pending-XXXXXX";
        std::ifstream src(field->GetTempFileName(), std::ios::binary);
        int fd = src ? mkstemp(staging) : -1;
        FILE *dst = fd < 0 ? NULL : fdopen(fd, "wb");
        bool ok = dst != NULL;
        if (dst) {
          char buf[32768];
          while (ok && src) {
            src.read(buf, sizeof(buf));
            const size_t n = static_cast<size_t>(src.gcount());
            ok = fwrite(buf, 1, n, dst) == n;
          }
          ok = fclose(dst) == 0 && ok && src.eof() && !src.bad();
        } else if (fd >= 0) {
          close(fd);
        }
        if (!ok || rename(staging, target.c_str()) != 0) {
          if (fd >= 0) std::remove(staging);
          response->setHttpReturnCode(500);
          return fromString("Could not save uploaded file", response);
        }
        myUploadRepo->reload();
        return fromString("OK", response);
      }

    } uploader;


    class ListUploadedFiles: public DynamicPage
    {
      bool getPage(HttpRequest* request, HttpResponse *response)
      {
        std::string json = "{ \"data\" : [";
        std::lock_guard<std::mutex> guard(uploadMutex);
        std::set< std::string >* filenames = myUploadRepo->getFilenames();
        std::set<std::string>::iterator it = filenames->begin(); 
        while (it != filenames->end())
        {
          json += std::string("\"") + escape_json(it->c_str()) + '\"';
          if (++it != filenames->end()) 
            json += ", ";
        }
        json += "] }";
        
        return fromString(json, response);
      }

    } listUploadedFiles;
    
  public:
    MyDynamicRepository() : DynamicRepository()
    {
      add("uploader",&uploader);
      add("getListUploadedFiles.txt", &listUploadedFiles);
    }
};

/***********************************************************************/

int main()
{
  // connect signals
  sigset_t stopSignals;
  sigemptyset(&stopSignals);
  sigaddset(&stopSignals, SIGTERM);
  sigaddset(&stopSignals, SIGINT);
  if (pthread_sigmask(SIG_BLOCK, &stopSignals, nullptr)) return 1;
  
  NVJ_LOG->addLogOutput(new LogStdOutput);

  if (mkdir(UPLOAD_DIR, 0755) != 0 && errno != EEXIST) {
    perror(UPLOAD_DIR);
    return 1;
  }
  webServer = new WebServer;
  //webServer->setUseSSL(true, "../myCert.pem");
  
  LocalRepository myLocalRepo("", "./html");
  webServer->addRepository(&myLocalRepo);

  myUploadRepo = new LocalRepository("upload", "./upload");

  MyDynamicRepository myRepo;
  webServer->addRepository(&myRepo);
  webServer->addRepository(myUploadRepo);
  
  webServer->startService();

  int received = 0;
  const int result = sigwait(&stopSignals, &received);
  webServer->stopService();
  delete webServer;
  if (result) return 1;
  
  LogRecorder::freeInstance();
  
  delete myUploadRepo;
  
  return 0;
}


