###############  CMakeLists for libnavajo build   ######################
#  Written by T. DESCOMBES (thierry.descombes@gmail.com)               #
#                                                                      #
#  To create an Xcode project:                                         #
#         cmake -G Xcode .                                             #
###############             cmake version          #####################

cmake_minimum_required(VERSION 3.8...3.10)

###############              Project name          #####################
project(libnavajo)

###############            version variables           #####################
# VERSION is the upstream version; PACKAGE_RELEASE is the packaging revision.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
  "${CMAKE_CURRENT_SOURCE_DIR}/PACKAGE_RELEASE")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" LIBNAVAJO_VERSION)
string(STRIP "${LIBNAVAJO_VERSION}" LIBNAVAJO_VERSION)
if(NOT LIBNAVAJO_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "VERSION must contain major.minor.patch")
endif()
string(REGEX MATCH "^[0-9]+" LIBNAVAJO_MVERSION "${LIBNAVAJO_VERSION}")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/PACKAGE_RELEASE" LIBNAVAJO_PACKAGE_RELEASE)
string(STRIP "${LIBNAVAJO_PACKAGE_RELEASE}" LIBNAVAJO_PACKAGE_RELEASE)
if(NOT LIBNAVAJO_PACKAGE_RELEASE MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "PACKAGE_RELEASE must contain a positive integer")
endif()
set(LIBNAVAJO_DISPLAY_VERSION "${LIBNAVAJO_VERSION}-alpha.1")
message(STATUS "libNavajo ${LIBNAVAJO_DISPLAY_VERSION} (ABI ${LIBNAVAJO_MVERSION}, package release ${LIBNAVAJO_PACKAGE_RELEASE})")

# Generate metadata outside the source templates (also for in-source builds).
configure_file(Doxyfile.in "${CMAKE_CURRENT_BINARY_DIR}/Doxyfile" @ONLY)
foreach(el 7 9 10)
  configure_file("rpmbuild/libnavajo.el${el}.spec.in"
    "${CMAKE_CURRENT_BINARY_DIR}/packaging/libnavajo.el${el}.spec" @ONLY)
endforeach()
set(LIBNAVAJO_BUILD_DATE `/bin/date +%s`)

###############            Minimal flags           #####################
IF(${UNIX})
  set (CMAKE_CXX_FLAGS " -Wall -O3 -g -DLINUX -Wextra -Wno-unused -fexceptions -fPIC -D_REENTRANT -DLIBNAVAJO_SOFTWARE_VERSION=\"\\\"${LIBNAVAJO_DISPLAY_VERSION}\\\"\" -DDEBUG_TRACES")
  if (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER 4.8 AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 4.9)
    add_definitions(-std=c++11)
  endif()
ENDIF(${UNIX})

IF(${APPLE})
  set (CMAKE_CXX_FLAGS " -Wall -fPIC -fno-common -O3 -D__darwin__ -D__x86__ -fPIC -fno-common -D_REENTRANT -DLIBNAVAJO_SOFTWARE_VERSION=\"\\\"${LIBNAVAJO_DISPLAY_VERSION}\\\"\" ")
ENDIF(${APPLE})

if(NOT DEFINED CMAKE_MACOSX_RPATH)
  set(CMAKE_MACOSX_RPATH 0)
endif()

#######   Check the compiler and set the compile and link flags  #######
set(CMAKE_BUILD_TYPE Debug)

###############          openssl include/lib dir        #####################
find_package(OpenSSL REQUIRED)
option(LIBNAVAJO_HTTP2 "Build experimental HTTP/2 support (requires nghttp2)" OFF)
if(LIBNAVAJO_HTTP2)
  if(OPENSSL_VERSION VERSION_LESS "1.1.1")
    message(FATAL_ERROR "HTTP/2 support requires OpenSSL 1.1.1 or later")
  endif()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(NGHTTP2 REQUIRED IMPORTED_TARGET libnghttp2>=1.41.0)
endif()
option(LIBNAVAJO_HTTP3 "Experimental localhost HTTP/3 (OpenSSL QUIC + nghttp3)" OFF)
if(LIBNAVAJO_HTTP3)
  find_package(OpenSSL 3.5 REQUIRED)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(NGHTTP3 REQUIRED IMPORTED_TARGET libnghttp3>=1.8.0)
endif()
include_directories (${OPENSSL_INCLUDE_DIR})

###############          zlib include/lib dir        #####################
find_package(ZLIB REQUIRED)
include_directories(${ZLIB_INCLUDE_DIRS})


###############      library extension  #####################
IF(${UNIX})
  SET(LIBRARY_PROPERTIES ${LIBRARY_PROPERTIES}
    SUFFIX ".so"
    )
ENDIF(${UNIX})

IF(${APPLE})
  SET(LIBRARY_PROPERTIES ${LIBRARY_PROPERTIES}
    VERSION "${LIBNAVAJO_VERSION}"
    SOVERSION "${LIBNAVAJO_MVERSION}"
    SUFFIX ".dylib"
    )
ENDIF(${APPLE})

###############             Library files           #####################

file(GLOB sources_lib
  ${PROJECT_SOURCE_DIR}/src/LocalRepository.cc
  ${PROJECT_SOURCE_DIR}/src/LogRecorder.cc
  ${PROJECT_SOURCE_DIR}/src/LogFile.cc
  ${PROJECT_SOURCE_DIR}/src/LogSyslog.cc
  ${PROJECT_SOURCE_DIR}/src/LogStdOutput.cc
  ${PROJECT_SOURCE_DIR}/src/WebServer.cc
  ${PROJECT_SOURCE_DIR}/src/Http2.cc
  ${PROJECT_SOURCE_DIR}/src/Http3.cc
  ${PROJECT_SOURCE_DIR}/src/WebSocketClient.cc
  ${PROJECT_SOURCE_DIR}/src/MPFDParser/Parser.cc
  ${PROJECT_SOURCE_DIR}/src/MPFDParser/Field.cc
  ${PROJECT_SOURCE_DIR}/src/MPFDParser/Exception.cc
  )

 file(GLOB headers_lib ${PROJECT_SOURCE_DIR}/include/libnavajo/* )
 file(GLOB mpfdHeaders_lib 
		      ${PROJECT_SOURCE_DIR}/include/MPFDParser/Field.h 
		      ${PROJECT_SOURCE_DIR}/include/MPFDParser/Exception.h 
		      ${PROJECT_SOURCE_DIR}/include/MPFDParser/Parser.h
 )

set(INSTALL_LIB_DIR lib CACHE PATH "Installation directory for libraries")

###############          Output directory          #####################
set(LIBRARY_OUTPUT_PATH "${CMAKE_BINARY_DIR}/lib")
set(EXECUTABLE_OUTPUT_PATH "${CMAKE_BINARY_DIR}/bin")

###############      build the library     #####################

add_library(navajo SHARED ${sources_lib} ${headers_lib} )
add_library(navajoStatic STATIC ${sources_lib} ${headers_lib} )

set_target_properties (navajo PROPERTIES VERSION ${LIBNAVAJO_VERSION} SOVERSION ${LIBNAVAJO_MVERSION})
set_target_properties(navajoStatic PROPERTIES OUTPUT_NAME navajo)

include_directories (${PROJECT_SOURCE_DIR}/include)

target_link_libraries(navajo ${OPENSSL_LIBRARIES})
target_link_libraries(navajo ${ZLIB_LIBRARIES})
if(LIBNAVAJO_HTTP2)
  foreach(target navajo navajoStatic)
    target_compile_definitions(${target} PRIVATE LIBNAVAJO_HAVE_HTTP2=1)
    target_link_libraries(${target} PkgConfig::NGHTTP2)
  endforeach()
endif()

if(LIBNAVAJO_HTTP3)
  foreach(target navajo navajoStatic)
    target_compile_definitions(${target} PRIVATE LIBNAVAJO_HAVE_HTTP3=1)
    target_link_libraries(${target} PkgConfig::NGHTTP3)
  endforeach()
endif()

############### install the library ###################
#install(TARGETS navajo DESTINATION lib)

install(FILES ${headers_lib} DESTINATION include/libnavajo COMPONENT headers)
install(FILES ${mpfdHeaders_lib} DESTINATION include/MPFDParser COMPONENT headers)
install(TARGETS navajo LIBRARY DESTINATION lib COMPONENT libraries)

install(TARGETS navajoStatic ARCHIVE DESTINATION lib LIBRARY DESTINATION lib COMPONENT libraries)

############### navajoPrecompiler binary generation ###################
file( GLOB  navajoPrecompiler_source ${PROJECT_SOURCE_DIR}/src/navajoPrecompiler.cc )

add_executable(navajoPrecompiler ${navajoPrecompiler_source})

target_link_libraries(navajoPrecompiler ${OPENSSL_LIBRARIES})
target_link_libraries(navajoPrecompiler ${ZLIB_LIBRARIES})

install(TARGETS navajoPrecompiler DESTINATION bin COMPONENT headers)


############### document file generation ###################
find_package(Doxygen)
if(DOXYGEN_FOUND)
add_custom_target(doc
${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
COMMENT "Generating API documentation with Doxygen" VERBATIM
)
endif(DOXYGEN_FOUND)

