//********************************************************
/**
 * @file  LogOutput.hh 
 *
 * @brief Generic log output (abstract class)
 *
 * @author T.Descombes (thierry.descombes@gmail.com)
 *
 * @version 1        
 * @date 19/02/15
 */
//********************************************************

#ifndef LOGOUTPUT_HH_
#define LOGOUTPUT_HH_

#include <string>

  /// Severity used to route and format log messages.
  typedef enum 
  {
        NVJ_DEBUG, ///< Diagnostic detail.
        NVJ_INFO, ///< Informational event.
        NVJ_WARNING, ///< Recoverable warning.
        NVJ_ALERT, ///< Operator attention requested.
        NVJ_ERROR, ///< Operation failed.
        NVJ_FATAL ///< Fatal error.
  } NvjLogSeverity;


  class LogOutput
  {
    bool withDateTime;
    bool withEndline;

    protected:
      /// Select timestamp formatting.
      inline void setWithDateTime(bool b) { withDateTime=b; };
      /// Select trailing newline formatting.
      inline void setWithEndline(bool b) { withEndline=b; };

 
    public:
      LogOutput(): withDateTime(true),withEndline(false) { };
      /// Prepare the output destination.
      virtual void initialize() = 0;
      /// Write one message with severity and optional context.
      virtual void append(const NvjLogSeverity& l, const std::string& m, const std::string &details) = 0;
      virtual ~LogOutput() {};
      /// Check whether to include a timestamp.
      inline bool isWithDateTime() { return withDateTime; };
      /// Check whether to append a newline.
      inline bool isWithEndline() { return withEndline; };

  };


#endif
