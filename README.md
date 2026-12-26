# libNavajo · Web interfaces and REST APIs for C++

![libNavajo — HTTP/1.1, HTTP/2, HTTP/3, WebSocket, JWT and precompiled HTML](img/libnavajo.svg)

**Ship a web interface inside your C++ executable.** Compile HTML, CSS,
JavaScript and images into your application, expose live data through REST
endpoints and push updates to the browser over WebSocket. Your handlers
can read application state directly, without a separate web server.

[Build the seven examples](EXAMPLES-BUILD.md) · [HTTP/2 guide](HTTP2-ALPHA.md) · [HTTP/3 guide](HTTP3-ALPHA.md) · [LGPL v3](https://github.com/titi38/libnavajo/blob/master/LICENSE)

## What can you build?

| Feature | How it works in 2.4.0 | Try it |
| --- | --- | --- |
| Precompiled HTML | Bundle a complete frontend with `navajoPrecompiler` and serve it from the executable. | [Embedded assets](https://github.com/titi38/libnavajo/tree/master/examples/1_basic) |
| HTTP/1.1 | Combine static files, dynamic pages and JSON APIs over HTTP or HTTPS. Enabled by default. | [Multipart uploads](https://github.com/titi38/libnavajo/tree/master/examples/5_multipart) |
| WebSocket | Send events in both directions over WS or WSS using an HTTP/1.1 upgrade. | [Multi-user chat](https://github.com/titi38/libnavajo/tree/master/examples/4_wsChat) |
| JWT authorization | Use Bearer callbacks to verify a signature, check expiry and enforce permissions per route. | [Two roles over HTTPS](https://github.com/titi38/libnavajo/tree/master/examples/6_authorization) |
| HTTP/2 | Multiplex requests over a TLS connection with nghttp2. Experimental and opt-in. | [Enable HTTP/2](HTTP2-ALPHA.md) |
| HTTP/3 | Serve the same routes over QUIC with OpenSSL and nghttp3. Experimental and limited to IPv4 loopback. | [Compare all three protocols](HTTP3-ALPHA.md) |

## New in 2.4 · Native multipart uploads

The [native C++11 reader](MULTIPART.md) handles file uploads and repeated
fields without an external multipart parser. HTTP/1.1 streams file data to
temporary storage. The optional HTTP/2 and HTTP/3 adapters buffer the body
before dispatch. In a page callback, use `request->getUploadedFile("file")`
for one file or `request->getUploadedFiles()` for all uploads.

**Upgrading from 2.3** — Rebuild consumers against the new headers. The old
MPFDParser symbols are gone. Review the [migration notes](MULTIPART.md#migration-and-abi)
before replacing an installed library.

## From a directory to an embedded interface

[Example 1](https://github.com/titi38/libnavajo/tree/master/examples/1_basic)
combines a frontend stored in the executable with a page generated at runtime.
Its Makefile turns the asset directory into a C++ source file and links it
with the application. The server registers both repositories before startup:

```cpp
// The generated repository serves index.html and its assets.
PrecompiledRepository frontend("");
server.addRepository(&frontend);

// page is an application-defined DynamicPage instance.
DynamicRepository routes;
routes.add("/dynpage.html", &page);
server.addRepository(&routes);
```

Keep the page and repositories alive until the server stops. You can also
serve editable files from disk with `LocalRepository`. The library handles
cookies, sessions, gzip, multipart uploads and logging.

## Transport options

HTTP/1.1 works with the default build. For HTTP/2, configure with
`-DLIBNAVAJO_HTTP2=ON` and call `setHttp2Enabled(true)` with TLS configured.
For the local HTTP/3 demo, use `-DLIBNAVAJO_HTTP3=ON` and
`setHttp3LoopbackEnabled()`. This binds both TCP and UDP to `127.0.0.1`.

Select the transport before `startService()`. Use HTTP/1.1 for Bearer or
client-certificate authentication in this version. The protocol guides
describe the additional stream and buffering limits.

The default request body limit is 64 MiB and the default WebSocket message
limit is 16 MiB. Both are configurable. The optional transports have additional
limits. Rebuild consumers against the headers shipped with the library.

## 1. Build and install

### 1.1 Default build on Debian and Ubuntu

The default build uses OpenSSL and zlib. Neither optional transport is required.
The commands below use the CMake 3.13+ command line. With CMake 3.8–3.12,
configure from an empty build directory using `cmake ..` and run `cmake --build .`.

```sh
sudo apt install build-essential cmake pkg-config libssl-dev zlib1g-dev
git clone https://github.com/titi38/libnavajo.git
cd libnavajo
cmake -S . -B build
cmake --build build --parallel
make -C examples/1_basic NAVAJO_BUILD_DIR=../../build
(cd examples/1_basic && ./example)
```

Open `http://localhost:8080/` and `http://localhost:8080/dynpage.html`.
Stop the server with Ctrl+C. Build the documentation to enable `/docs/`.

| Optional component | Additional packages or tools |
| --- | --- |
| HTTP/2 | `libnghttp2-dev` (1.41+) |
| HTTP/3 | `libnghttp3-dev` (1.8+), OpenSSL 3.5+ with QUIC server APIs |
| API reference | `doxygen`, `graphviz` |
| Loopback tests | Python 3, OpenSSL CLI, curl with the requested protocols |

Package versions vary by distribution release. Check them with
`pkg-config --modversion openssl libnghttp2 libnghttp3` before building both transports.

### 1.2 API reference and staged installation

Install Doxygen and Graphviz before configuring the documentation target.
From the repository root:

```sh
sudo apt install doxygen graphviz
cmake -S . -B build
cmake --build build --target doc
```

Open `docs/html/index.html`. To inspect a staged install with CMake 3.15+
without changing system files, run:

```sh
stage=$(mktemp -d)
DESTDIR="$stage" cmake --install build --prefix /usr
find "$stage/usr" -print
```

The staging tree contains headers, shared and static libraries and
`navajoPrecompiler`. For a system installation use the installation prefix
appropriate for your platform. The release number in `VERSION` identifies the software.
The server and API reference use the same release number. `ABI_VERSION`
independently controls the shared library filename and its major controls
the SONAME. Release 2.4.0 uses ABI 3.0.0 (`libnavajo.so.3`).

For Debian package builds see `dpkgBuild.sh`. For RPM builds, CMake generates
the spec files under `build/packaging/` from the templates in `rpmbuild/`.
The packaging revision comes from `PACKAGE_RELEASE`. For an upstream release,
update `VERSION`, reset the revision to 1 and record the changes in the changelog.

### Local Debian packages and runtime coexistence

Run `./dpkgBuild.sh` on a native Debian/Ubuntu build host with CMake 3.15+,
a C++ compiler, dpkg-dev, OpenSSL and zlib development files. The script accepts
the same optional transport flags as CMake. It uses dpkg-shlibdeps with the
host's package database. The script produces two local binary packages.

- `libnavajo3` contains the versioned shared object and SONAME link. Install
  this package alone to retain the old all-in-one `libnavajo` package and its
  ABI 2 library. Check the planned transaction with `apt -s install ./...deb`.
- `libnavajo-dev` contains the headers, linker symlink, static library and
  navajoPrecompiler. It conflicts with the old all-in-one package. Installing
  it can remove ABI 2. Use a separate build host, a container or a staged
  prefix until all clients and plugins have migrated.

Both Debian packages use version `2.4.0-1`. Rebuild clients against matching headers and inspect their
NEEDED entries with `readelf -d`. Check the actual running processes after
restarting them before retiring ABI 2. These packages are for local testing.
Archive submission still needs Debian source packaging and license review.

### **1.3 Log Management**

libnavajo is a comprehensive framework that includes its own centralized and efficient log management system. If not initialized, log messages are lost.

Three types of output are available. These inherit from the abstract class `LogOutput` and allow the addition of new log types to the standard output, a file, or the syslog journal.

`LogRecorder` is implemented as a singleton. It is accessed via the method `getInstance()`, which returns the unique instance of the object, creating it if it does not already exist.

*![Class Diagram of the Log Management System](img/fig1.png)*

*Fig. : Class Diagram of the Log Management System*


A macro `NVJ_LOG` simplifies logging calls by acting as a shortcut for `LogRecorder::getInstance()`. To initialize the log system, simply add instances of objects derived from `LogOutput`.

For displaying logs on the standard output, add the following at the beginning of your application:  
```C++
NVJ_LOG->addLogOutput(new LogStdOutput);
```

For writing logs to the file `navajo.log`:  
```C++
NVJ_LOG->addLogOutput(new LogFile("navajo.log"));
```

To add entries to the syslog with the identifier `navajo`:  
```C++
NVJ_LOG->addLogOutput(new LogSyslog("navajo"));
```

To write a message to all the added outputs, use the `append()` method, which takes two parameters: the message and a severity level.

There are six levels:  
`NVJ_DEBUG`, `NVJ_INFO`, `NVJ_WARNING`, `NVJ_ALERT`, `NVJ_ERROR`, and `NVJ_FATAL`.

**Example usage:**

```C++
NVJ_LOG->append(NVJ_INFO, "This is an info log message");
```

By default, `NVJ_DEBUG` messages are ignored. If you want to display them, set your `LogRecorder` to "debug" mode:  
```C++
`NVJ_LOG->setDebugMode(true);`
```

To release all resources, simply use:
```C++
LogRecorder::freeInstance();
```

## **2\. The Web Server**

### **2.1 Basic Principle**

A web server implements the HTTP 1.1 protocol as defined in the RFC 2616 specifications. Its role is to respond to resource requests from clients, which are addressed using a URL (Uniform Resource Locator).

The `WebServer` object in libnavajo fully manages the operation of one or more HTTP servers.  
The `WebServer` creates listening sockets—one per IP protocol (i.e., two for IPv4 and IPv6)—and manages the lifecycle of connections.

Each instance of the `WebServer` object is designed to start in its own execution thread. It then creates a connection pool (20 threads by default).

The web server receives resource requests and must tailor the response to the different protocol versions and features supported by the client.

For example, when my browser (Firefox) attempts to connect to the page  
[`http://localhost:8080/dynpage.html?param1=34`](http://localhost:8080/dynpage.html?param1=34),

the generated HTTP request is as follows:

```plaintext
GET /dynpage.html?param1=34 HTTP/1.1  
Accept:text/html,application/xhtml+xml,application/xml;q=0.9,image/webp,\*/\*;q=0.8  
Accept-Encoding:gzip, deflate, sdch  
Accept-Language:fr-FR,fr;q=0.8,en-US;q=0.6,en;q=0.4  
Cache-Control:max-age=0  
Connection:keep-alive  
Host:localhost:8080  
...
```
### When a client (browser) makes a request, the server must generate a response based on the metadata contained in the request headers.

For example, `Accept-Encoding: gzip` will be interpreted by the server, which will automatically compress the content of responses if they are large enough. Connections will use the keep-alive mechanism, which is the default mode in HTTP 1.1. The `WebServer` will therefore use persistent TCP connections, allowing it to respond to multiple requests using the same socket. Otherwise, the connection would have been closed after each response.

An instance of `WebServer` has a list of repositories that reference the available resources. These are `WebRepository` objects. It queries them one by one until it finds the requested resource, in this case: `/dynpage.html`. If it does not belong to any repository, the server will respond with a standardized error message: **"404 \- Not Found"**.

In the case of our sample application, the code **"200 OK"** is returned, followed by a new server header and the resource, here in uncompressed HTML format.

### **2.2 Lifecycle of WebServer**

As a picture is worth a thousand words, I invite you to refer to this **figure**:

*![Sequence Diagram of a libnavajo Application](img/fig2.png)*

*Fig.: Sequence Diagram of a libnavajo Application*

A **libnavajo application** always begins by instantiating a `WebServer` object. It then passes its configuration parameters and adds repositories to it.

Finally, you need to activate the service by calling the method `startService()`. The server will fully initialize and start responding to incoming requests.

When the service is stopped, the server processes any pending requests before shutting down and releasing resources.

### **2.3 Creating and Configuring a WebServer**

#### **2.3.1 Creation**

Implementing a Navajo web server within an application only requires a few lines of code:  
```C++
// Include all the prototypes and predicates from libnavajo
#include "libnavajo/libnavajo.hh"

// Create an instance of WebServer
auto webServer = std::make_unique<WebServer>();
```

And that's it\! We have created our first web server that listens on port 8080\!

#### **2.3.2 HTTPS Configuration**

We will now start our server on a different port. Port 8443 is more suitable for an HTTPS server:  
```C++
webServer->listenTo(8443);
```

*✍️ Creating a socket on a TCP port \< 1024 is reserved for the root user on Unix systems.*

To start the server in HTTPS mode, you will need a key/certificate pair. If you do not have one for your machine, you can generate a self-signed pair. To do this, use the following Unix `openssl` commands:  
```bash
$ openssl req -x509 -nodes -days 365 -newkey rsa:2048 -keyout mykey.pem -out mycert.pem
```
⚠️ This certificate is not signed by a recognized certificate authority, so your browser will display a warning message.

We need to concatenate the key and certificate:  
```bash
$ cat mykey.pem >> mycert.pem
```
To enable SSL mode on our web server, simply add:  
```C++
webServer->setUseSSL(true, "mycert.pem");
```

This function activates SSL mode. Congratulations\! You've just created an HTTPS server\!

**2.3.3 X509 Authentication**

When SSL encryption is enabled, it is possible to activate X509 authentication based on Distinguished Names (DN).

To do this, simply provide your web server with a file containing all the concatenated public keys of the certificate authorities, followed by a list of authorized DNs:  
```C++
webServer->setAuthPeerSSL(true, "ca-cnrs.pem");

webServer->addAuthPeerDN("/C=FR/O=CNRS/OU=UMR5821/CN=Thierry Descombes/emailAddress=...");
```

The browser will then request a certificate when trying to access the page. Access to the resource is granted only if the certificate's DN is valid.

###  **2.3.4 Other Authentication Methods**

**Bearer tokens and JWTs.** Register `setAuthBearerDecodeCallbacks()` before
starting the HTTPS server. The application supplies the verifier, expiry
extractor and optional scope check. The library runs them for each Bearer
request, including requests on a reused connection.

[Example 6](https://github.com/titi38/libnavajo/tree/master/examples/6_authorization)
uses OpenSSL and JsonCpp to verify RS256 tokens issued by a local Python client.
A reader can access `/api/profile` (200) but lacks the scope for `/api/admin`
(403). Missing or expired credentials return 401. The example implements a
restricted token format for demonstration.

**Basic authentication.** Configure credentials in one of two ways:

Either by specifying login/password pairs using the function, repeated as many times as there are accounts to authorize:  
```C++
webServer->addLoginPass("login", "password");
```

Or by using the system's PAM (Pluggable Authentication Module) authentication:  
```C++
webServer->usePamAuth("/etc/pam.d/login");
```

And optionally limiting access to specific accounts:  
```C++
webServer->addAuthPamUser("descombes");  
webServer->addAuthPamUser("znets");
```

⚠️ Credential theft over HTTP is possible. These methods should be reserved for HTTPS servers.

### **2.3.5 Access Restrictions**

You can restrict access to your server to specific networks or machines. This can be done using the `IpNetwork` object from libnavajo, which allows easy manipulation of IPv4 and IPv6 network addresses:  
```C++
webServer->addHostsAllowed(IpNetwork(string("127.0.0.0/8")));
webServer->addHostsAllowed(IpNetwork(string("192.168.0.0/24")));
```

The server will only respond to requests from the `192.168.0.0/24` network or the loopback network (`localhost`).

The methods `listenIpV4only` and `listenIpV6only` allow you to restrict access to either an IPv4 or IPv6 network by creating only one listening socket.

### **2.3.6 Adding Repositories**

Adding web repositories (`WebRepository` objects), which we'll cover in more detail later, is done via calls to the `addRepository` method:  
```C++
webServer->addRepository(myRepo);
```

### **2.4 Starting and Stopping**

The `WebServer` starts responding to requests after calling the `startService` method:  
```C++
webServer->startService();
```

The process starts in a new thread. You can then use the `wait` method, which will block as long as the web server is running.

The `WebServer` stops after calling `stopService`:
```C++
webServer->stopService();
```

The function does not return control until the complete shutdown of the web server. The object can then be destroyed.

---

## **3\. Web Repositories (`WebRepository`)**

A `WebRepository` defines a set of resources that can be returned to the client.

The `WebRepository` class is abstract and only contains two pure virtual methods: `getFile`, which returns the resource (URL) if found, and `freeFile`, which releases memory.

As shown in next **figure**, in the current version of libnavajo, there are three types of `WebRepository` to manage:

1. **LocalRepository**: For resources stored locally on disk.  
2. **PrecompiledRepository**: For pre-compiled resources.  
3. **DynamicRepository**: For dynamically generated content.

*![The Three Types of WebRepository](img/fig3.png)*

*Fig. : The Three Types of WebRepository*

*✍️ When a requested URL ends with a `/`, the web server will attempt to return the `index.html` file.*  
*URLs are case-sensitive, regardless of the repository.*

### ***3.1 Local Repositories***

The `LocalRepository` object allows you to add local directories from which the libnavajo server will serve files.

First, create an instance of the object:  
`LocalRepository myLocalRepo;`

Then, add a resource directory, which will be recursively traversed through all its subdirectories:  
```C++
myLocalRepo.addDirectory("/docs", "../../docs/html");
```

In our example program, `../../docs/html` corresponds to the relative path to the project's Doxygen documentation, previously generated using the `cmake --build build --target doc` command. The entire repository is attached to the `docs` folder located at the root of the web hierarchy.

The repository can then be added to the repositories served by the server:  
```C++
webServer->addRepository(&myLocalRepo);
```

Accessing `http://myServer:8080/docs/` will refer to the file `../../docs/html/index.html`.

*✍️ You can, of course, add multiple directories to serve through your `LocalRepository`.*

### ***3.2 Precompiled Repositories***

With `PrecompiledRepository`, the application ships its frontend in the
executable. Deploy the binary with its runtime dependencies and the interface
travels with it. Rebuild the executable when assets change, or serve frequently
edited files from a separate `LocalRepository`.

The `navajoPrecompiler` tool, which is part of the framework, generates an implementation of the `PrecompiledRepository` class containing your precompiled repository. It takes the root directory (relative or absolute) as an argument and generates an implementation of the `PrecompiledRepository` class, which you must compile with your application.

In our example program, the command:
`navajoPrecompiler exampleRepository > PrecompiledRepository.cc`

generates a file `PrecompiledRepository.cc` that implements the `PrecompiledRepository` class.

You can now simply create an instance of `PrecompiledRepository` and add it to the server's repositories:  
`PrecompiledRepository myPrecompiledRepo("/");`  
`webServer->addRepository(&myPrecompiledRepo);`

Your repository is then attached to the root `/` of the server.

*✍️ In the current implementation, there can be only one precompiled repository per application.*  
*When a file is compressed (with a `.gz` extension) in a precompiled repository, the libnavajo framework will decompress it on the fly or return the resource as-is to the client if it supports compression. This feature allows for a smaller repository, optimizing memory usage.*

### ***3.3 Dynamic Repositories***

Unlike the previous sections, it is possible to create a repository of dynamic pages, which consists of web pages generated on demand. Implementing these pages allows you to handle interactivity in your interface, analyze form values, or display information related to the operation of your application.

A dynamic repository is easily instantiated and requires no parameters:  
`DynamicRepository myRepo;`

It consists exclusively of dynamic pages (`DynamicPage`), which we will cover in another article. These pages are added with their absolute URL using the `add()` method:  
`myRepo.add("/dynpage.html", &page1);`

As you may have noticed, there are no constraints on the extension or the name of a dynamic page (here, `.html`).

As with other repositories, adding it to the server is done with:  
`webServer->addRepository(&myRepo);`

# 

### **4\. Dynamic Content and Web Application Design**

Now, let's dive into the mechanisms and objects that enable interactivity, specifically how to dynamically generate a page using the libnavajo framework.

#### **4.1 The `HttpRequest` and `HttpResponse` Objects**

Each request received by our `WebServer` instance generates two objects:

* **`HttpRequest`**: Contains all the request parameters, accessible via various accessors such as the requested URL, request type (GET, POST, etc.), cookies, and more.  
* **`HttpResponse`**: Manages all the parameters for the response to be sent back to the client, including response content, its size, MIME type, cookies, etc.

These objects are then passed to the `WebRepository` through calls to the `getFile()` method. The `DynamicRepository`, which handles dynamic pages, is queried. If it contains the requested resource, it passes references to the `HttpRequest` and `HttpResponse` objects to the `DynamicPage` object, which uses them to dynamically generate the response.

*![Sequence Diagram of Dynamic Page Access](img/fig4.png)*

*Fig. : Sequence Diagram of Dynamic Page Access*

#### **4.2 Creating Dynamic Pages**

Every dynamic page must be instantiated at application startup. Let's look at an example of a dynamic libnavajo page that implements an access counter:

```C++
// Exemple : Création d'une page dynamique simple
class MyFirstDynamicPage : public DynamicPage {
    int nbUsed = 0;
    bool getPage(HttpRequest* request, HttpResponse* response) override {
        std::stringstream ss;
        ss << “<html><body>This page has been accessed "
 	     << ++nbUsed << " times</body></html>"; 
        return fromString(ss.str(), response);  
    }
} myFirstDynamicPage;
```

In this example, we use the `fromString()` function (inherited from `DynamicPage`) to generate the response content from a string. The response could also be in binary format (e.g., an image or a downloadable file).

The page can then be added to our dynamic repository:

`DynamicRepository myRepo;`  
`myRepo.add("/index.html", &myFirstDynamicPage);`

Note that you can use any extension (`.html`, `.txt`, etc.) to serve dynamic content. The HttpResponse object determines the MIME type based on the file extension by default, but you can override it using:

`response->setMimeType("text/html");`

Dynamic content is automatically deallocated by the `WebServer` after the resource is served to the client.

#### **4.3 Handling HTTP Parameters**

There are two main ways to send parameters to the server: **GET** and **POST**.

* **GET** parameters are passed directly in the URL (e.g., `http://myserver/mypage.html?param1=value1&param2=value2`). The URL length is limited, so it is not recommended for long data.  
* **POST** parameters are sent within the HTTP request body, making them invisible in the URL. There is no theoretical size limit.

Regardless of the method, you can retrieve parameter values using the `HttpRequest` object:

`std::vector<std::string> myParams = request->getParameterNames();`  
`std::string param1 = request->getParameter("param1");`

To convert a parameter value to a different type:

```C++
int paramValue = 0;  
try {
  if (!request->getParameter("param1", paramValue)) {   
    response->setStatusCode(400);
    return fromString("Bad Request: Missing 'param1'", response); }  
  paramValue = getValue<int>(request->getParameter("param1"));  
} catch (...) {
    // Handle std::bad_cast exception
}
```

#### **4.4 Using Cookies**

HTTP cookies are small pieces of data stored in the browser and sent with every request. They help add statefulness to the otherwise stateless HTTP protocol (defined in RFC6265). Cookies are commonly used to manage session data, user preferences, and other browser-side information.

To create cookies, use the `addCookie()` method of the `HttpResponse` object:

`response->addCookie("username", "JohnDoe", 3600, 0, "/", "", true, true);`

* **Name/Value**: The key-value pair for the cookie.  
* **maxAge**: Validity period in seconds.  
* **expiresTime**: Expiration date (in Unix timestamp).  
* **path**: Limits the scope of the cookie to a specific path.  
* **domain**: Limits the cookie to a specific domain.  
* **secure**: Sends the cookie only over HTTPS.  
* **httpOnly**: Restricts access to HTTP requests only (not accessible via JavaScript).

When receiving a request, use the following methods to retrieve cookies:

```C++
std::vector<std::string> cookieNames = request->getCookiesNames();  
std::string cookieValue = request->getCookie("username");
```

*✍️ Always treat cookies as potentially insecure and avoid storing sensitive data in them.*

#### **4.5 Managing Sessions**

Cookies are essential for managing sessions, which allow the server to identify each user. Libnavajo automatically handles sessions using cookies, associating a randomly generated session key with each client.

The `HttpRequest` object provides methods for session management:

```C++
std::vector<std::string> attrNames = request->getSessionAttributeNames();  
void* myAttr = request->getSessionAttribute("myAttr");  
request->setSessionAttribute("myAttr", (void*)data);  
request->removeSession();
```

Here’s an example that counts the number of accesses for each user:

```C++
class MySecondDynamicPage: public DynamicPage {
  bool getPage(HttpRequest* request, HttpResponse* response) {  
    int *count = (int*)request->getSessionAttribute("accessCount");
    if (count == nullptr) {  
      count = new int(0);
      request->setSessionAttribute("accessCount", count); 
    }
    (*count)++; 

    std::stringstream ss;
    ss << "<HTML><BODY>Welcome back! You've visited this page "
       << *count << " times.</BODY></HTML>";
    response->setMimeType("text/html");
    return fromString(ss.str(), response);
  }
} mySecondDynamicPage;
```


*✍️* *Do not store object instances as session attributes due to automatic deallocation.*

---

### **5\. Developing libnavajo Applications**

#### **5.1 Architecture: Moving Towards Full JavaScript Client Applications**

Today’s powerful JavaScript and CSS frameworks enable the creation of fully autonomous **Web 2.0 applications** that communicate with the server asynchronously via AJAX requests. This approach allows for a clear separation between the **presentation layer** (handled by JavaScript) and the **business logic** (written in C++).

A common approach is to use **AJAX polling** to repeatedly send requests to the server and update the UI based on the responses. The preferred format for data exchange is usually **JSON** due to its simplicity and efficiency.

####  **5.2 A Bit of Practice 😉**

Now that you are fully familiar with the libnavajo framework (yes, you are\! 😉), let’s dive into a concrete example: the **“2\_gauge”** project, which I’ve added to the available sources.

I’ve developed a gauge to monitor the server’s CPU usage. For rendering, I used a dedicated graphical API (there are many available). The gauge is refreshed every second using AJAX polling.

Below is the sequence diagram illustrating how the application functions.

*![Sequence Diagram of the Application](img/fig5.png)*

*Fig. : Sequence Diagram of the Application*

###  **Front-End Code (JavaScript)**

```javascript
<!-- We include jQuery for AJAX calls and Google Charts for drawing the gauge →  
<script src="https://code.jquery.com/jquery-3.6.0.min.js"></script>  
<script src="https://www.gstatic.com/charts/loader.js"></script>

<script>  
// Load Google Charts and initialize the gauge  
google.charts.load('current', { packages: ['gauge'] });  
google.charts.setOnLoadCallback(initChart);

function initChart() {  
    // Creating the chart object and setting initial data  
    const chart = new  
google.visualization.Gauge(document.getElementById('chart_div'));  
    const data = google.visualization.arrayToDataTable([  
        ['Label', 'Value'],  
        ['CPU', 0]  
    ]);

    // Chart options for colors and sizes  
    const options = {  
        width: 400, height: 120,  
        redFrom: 80, redTo: 100,  
        yellowFrom: 60, yellowTo: 80,  
        minorTicks: 5  
    };

    // Automatically refresh the gauge every second with AJAX polling  
    setInterval(() => updateAjax(chart, data, options), 1000);  
}

// Function to update the gauge with new data  
function updateChart(value, chart, data, options) {  
    data.setValue(0, 1, value);  
    chart.draw(data, options);  
}

// Function to fetch CPU usage from the server via AJAX  
function updateAjax(chart, data, options) {  
    $.ajax({  
        url: 'cpuvalue.txt',  
        success: function (value) {   
            // If the server returns a valid value, update the chart  
            if (value > 0) updateChart(value, chart, data, options);  
        },  
        error: function () {  
            console.error("Failed to fetch CPU value");  
        }  
    });  
}  
</script>

<!-- HTML element where the gauge will be rendered →  
<div id="chart_div"></div>
```

---

### **Back-End Code (C++)**

#### **Step 1: Retrieving CPU Load**

```C++
#include <fstream>  
#include <sstream>  
#include <string>

// Function to read CPU usage from /proc/stat  
// This function calculates the CPU load as a percentage  
int getCpuLoad() {  
    std::ifstream file("/proc/stat");  
    std::string line;  
    std::getline(file, line);  
    std::istringstream iss(line);

    // Read the CPU statistics  
    std::string cpu;  
    long user, nice, system, idle;  
    iss >> cpu >> user >> nice >> system >> idle;

    // Calculate the CPU load difference compared to the previous reading  
    static long prevTotal = 0, prevIdle = 0;  
    long total = user + nice + system + idle;  
    long totalDiff = total - prevTotal;  
    long idleDiff = idle - prevIdle;

    prevTotal = total;  
    prevIdle = idle;

    // Return CPU usage as a percentage  
    return totalDiff > 0 ? (100 * (totalDiff - idleDiff) / totalDiff) : 0;  
}
```

---

#### **Step 2: Creating a Custom DynamicRepository**

```C++
#include "libnavajo/libnavajo.hh"

// Base class to manage sessions  
class MyDynamicPage : public DynamicPage {  
protected:  
    // Check if the session is valid by looking for the "username" attribute  
    bool isValidSession(HttpRequest* request) {  
        return request->getSessionAttribute("username") != nullptr;  
    }  
};
```

---

#### **Step 3: Authentication Page**

```C++
// This page handles user authentication  
class Auth : public MyDynamicPage {  
  public:  
    bool getPage(HttpRequest* request, HttpResponse* response) override {  
      std::string login, password;  
          
      // Validate login and password from request parameters  
      if (request->getParameter("login", login)   
	  && request->getParameter("pass", password)   
	  && ((login == "libnavajo" && password == "libnavajo")   
	   || AuthPAM::authentificate(login.c_str(), password.c_str(),  
						"/etc/pam.d/login"))) {

        // If valid, create a session attribute for the user  
        auto username = std::make_shared<std::string>(login);  
        request->setSessionAttribute("username", username);

        // Return "authOK" if successful  
        return fromString("authOK", response);  
      }  
      // Return "authBAD" if authentication fails  
      return fromString("authBAD", response);  
    }  
} auth;
```

---

#### **Step 4: CPU Value Page**

```C++
// This page returns the current CPU usage as a plain text response  
class CpuValue : public MyDynamicPage {  
  public:  
    bool getPage(HttpRequest* request, HttpResponse* response) override {  
        // Check if the session is valid  
        if (!isValidSession(request)) {  
            return fromString("ERR", response);  
        }

        // Retrieve the current CPU load and send it as a response  
        int cpuLoad = getCpuLoad();  
        std::ostringstream ss;  
        ss << cpuLoad;  
        return fromString(ss.str(), response);  
    }  
} cpuValue;
```

---

#### **Step 5: Controller for Redirection**

```C++
// This controller handles redirection based on session status  
class Controller : public MyDynamicPage {  
public:  
    bool getPage(HttpRequest* request, HttpResponse* response) override {  
        // Handle user logout by removing the session  
        if (request->hasParameter("disconnect")) {  
            request->removeSession();  
        }

        // If the session is valid, forward to the gauge page; otherwise, to the login page  
        if (isValidSession(request)) {  
            response->forwardTo("gauge.html");  
        } else {  
            response->forwardTo("login.html");  
        }  
        return true;  
    }  
} controller;
```

---

#### **Step 6: Creating the MyDynamicRepository**

```C++
// Custom dynamic repository to handle different resources  
class MyDynamicRepository : public DynamicRepository {  
  public:  
    MyDynamicRepository() {  
        add("/auth.txt", &auth);  
        add("/cpuvalue.txt", &cpuValue);  
        add("/index.html", &controller);  
    }  
} myRepo;
```

---

### **Step 7: Main Server Implementation**

```C++
#include "libnavajo/libnavajo.hh"  
#include <memory>

// Main function to set up and run the web server  
int main() {  
    auto webServer = std::make_unique<WebServer>();  
    webServer->listenTo(8080);

    // Add local repository to serve static files  
    LocalRepository myLocalRepo;  
    myLocalRepo.addDirectory("/", "./html");  
    webServer->addRepository(&myLocalRepo);

    // Add the custom dynamic repository  
    webServer->addRepository(&myRepo);

    // Start the web server and wait for it to finish  
    webServer->startService();  
    webServer->wait();

    // Clean up logging resources  
    LogRecorder::freeInstance();  
    return 0;  
}
```

---

### **Project Structure**

* **gauge.html** → Contains the front-end code for displaying the gauge.  
* **login.html** → A simple login form for user authentication.  
* **cpuvalue.txt** → Provides the CPU usage as a percentage in text format.

### **Explanation of the Workflow**

* **AJAX Polling**: The gauge is updated every second by sending an AJAX request to `cpuvalue.txt`.  
* **Authentication**: A simple session-based authentication system.  
* **Redirection**: The controller redirects the user to the appropriate page based on the session status.

To illustrate libnavajo’s capabilities, consider a real-world example: a CPU usage gauge that updates every second using AJAX polling.

This project uses jQuery for AJAX calls and Google Charts for the graphical gauge. The server provides the data via dynamically generated content, protected with session-based authentication.

## **6\. HTML5 WebSockets**

Modern browsers support WebSockets. With this new protocol and its standardized API, JavaScript applications can communicate instantly with their servers.

### **6.1 WebSocket Protocol: Functionality and Standards**

The WebSocket protocol is defined by the IETF in RFC6455. It enables the establishment of **bi-directional** and **persistent** connections between a client and a server.

The server is referenced by a URI that follows the ABNF syntax:

`ws-URI = "ws:" "//" host [ ":" port ] path [ "?" query ]`

The protocol also allows the use of "secure WebSockets" based on SSL encapsulation, similar to HTTPS. The URIs for secure WebSockets look like:

`wss-URI = "wss:" "//" host [ ":" port ] path [ "?" query ]`

The default ports are **80** and **443**, similar to HTTP and HTTPS.

#### **6.1.1 WebSocket Handshake**

The client initiates the connection by sending a standard HTTP request. This allows the protocol to take advantage of HTTP headers, including authentication mechanisms. It also ensures compatibility with most proxies and firewalls.

The WebSocket connection request contains the headers: `Upgrade: websocket` and `Connection: Upgrade`. Here’s an example of the handshake:

makefile

Copier le code

`GET /chat HTTP/1.1`  
`Host: server.example.com`  
`Upgrade: websocket`  
`Connection: Upgrade`  
`Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==`  
`Origin: http://example.com`  
`Sec-WebSocket-Protocol: chat, superchat`  
`Sec-WebSocket-Version: 13`

The server responds with:

`HTTP/1.1 101 Switching Protocols`  
`Upgrade: websocket`  
`Connection: Upgrade`  
`Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=`  
`Sec-WebSocket-Protocol: chat`

The client sends a randomly generated key in the `Sec-WebSocket-Key` header. The server responds with `Sec-WebSocket-Accept`, which is derived from the client’s key.

**Note**: Managing WebSocket server resources can be challenging. Since WebSockets are persistent, their number can grow indefinitely, potentially overwhelming the server. It is crucial to implement security measures, such as:

* Only allowing authenticated clients (validated session cookies).  
* Limiting each session to a single WebSocket connection.  
* Using encrypted protocols (wss://).  
* Validating the origin header (`Origin`).

---

### **6.2 The WebSocket API**

Modern JavaScript engines implement the standardized WebSocket API as defined by the W3C. It provides a persistent, bi-directional connection between a client and server.

The interface is as follows:

```C++
const ws = new WebSocket("ws://localhost/test");

ws.onopen = function(evt) { console.log("Connection opened"); };  
ws.onclose = function(evt) { console.log("Connection closed", evt.reason); };  
ws.onmessage = function(evt) { console.log("Message received:", evt.data); };  
ws.onerror = function(evt) { console.error("Error:", evt.data); };
```

This simple implementation demonstrates how a client connects to a WebSocket server and handles events.

---

## **7\. Developing WebSocket Applications with libnavajo**

### **7.1 Implementing a WebSocket Server with libnavajo**

Libnavajo is a C++ web server that also supports WebSockets. It can manage web pages, cookies, sessions, and WebSockets seamlessly.

To get started, download and install libnavajo:

```bash
$ git clone https://github.com/titi38/libnavajo.git
$ make
$ sudo make install
```

#### **Handling WebSocket Connections**

Libnavajo processes HTTP requests in a connection pool. When it receives a WebSocket connection request, it handles it specifically. If the connection is established, the socket becomes persistent.

Each client is referenced by an `HttpRequest` object, which is created from the WebSocket request. It persists as long as the WebSocket connection is active.

---

### **Example: Minimal WebSocket Server**

```C++
#include "libnavajo/WebSocket.hh"  
#include <iostream>

// Define a WebSocket class that handles opening and receiving messages  
class MyWebSocket : public WebSocket {  
  public:  
    // Handle the opening handshake  
    bool onOpening(HttpRequest* request) override {  
      std::cout << "New WebSocket from host: "   
		    << request->getPeerIpAddress().str()  
                << " - socketId=" << request->getClientSockData()->socketId   
		    << std::endl;  
        return true;  
    }

    // Handle receiving a text message  
    void onTextMessage(HttpRequest* request, const std::string& message, const bool fin) override {  
        std::cout << "Message received: '" << message << "' from host "  
                  << request->getPeerIpAddress().str() << "\n";  
        sendTextMessage(request, "The message has been received!");  
    }  
} myWebSocket;

// Adding the WebSocket to the server  
int main() {  
    auto webServer = std::make_unique<WebServer>();  
    webServer->addWebSocket("/test", &myWebSocket);  
    webServer->listenTo(8080);  
    webServer->startService();  
    webServer->wait();  
    return 0;  
}
```

This minimal WebSocket server responds to incoming messages with a confirmation message.

---

### **7.2 A More Complex Example: Chat Application**

Let’s create a chat application with authentication. The project is split into two files: an HTML page and a C++ application.

#### **7.2.1 Authentication**

##### **JavaScript Client Code for Authentication**

```javascript
function connect() {  
    `$.ajax({
        `type: "POST",
        `url: "connect.txt",  
        `data: {
            login: $("#login-username").val(),  
            pass: $("#login-password").val() 
        },
        success: function(response) {  
            `if (response === 'authOK') connectWS();  
            else alert("Invalid username or password.");  
        },  
        beforeSend: function() {  
            console.log("Please wait...");  
        }  
    });  
}
```

---

##### **C++ Server Code for Authentication**

```C++
class MyDynamicRepository : public DynamicRepository {  
  public:  
    // Handle user login  
    class Connect : public DynamicPage {  
      public:  
        bool getPage(HttpRequest* request, HttpResponse* response) override {  
            std::string login, password;  
            if (request->getParameter("login", login) && request->getParameter("pass", password) &&  
                ((login == "libnavajo" && password == "libnavajo") ||  
                 AuthPAM::authentificate(login.c_str(), password.c_str(), "/etc/pam.d/login"))) {

                request->setSessionAttribute("username", std::make_shared<std::string>(login));  
                request->setSessionAttribute("wschat", std::make_shared<bool>(false));  
                return fromString("authOK", response);  
            }  
            return fromString("authBAD", response);  
        }  
    } connect;

    // Handle user logout  
    class Disconnect : public DynamicPage {  
      public:  
        bool getPage(HttpRequest* request, HttpResponse* response) override {  
            request->removeSession();  
            return noContent(response);  
        }  
    } disconnect;

    MyDynamicRepository() {  
        add("connect.txt", &connect);  
        add("disconnect.txt", &disconnect);  
    }  
} myDynRepo;
```

---

### **7.2.2 Handling WebSocket Messages**

```C++
class ChatWebSocket : public WebSocket {  
  public:  
    bool onOpening(HttpRequest* request) override {  
        if (!isValidSession(request)) return false;  
        setSessionIsConnected(request, true);  
        return true;  
    }

    void onClosing(HttpRequest* request) override {  
        setSessionIsConnected(request, false);  
    }

    void onTextMessage(HttpRequest* request, const std::string& message, const bool fin) override {  
        if (checkMessage(request, message))  
            sendBroadcastTextMessage(message);  
        else  
            sendCloseCtrlFrame(request, "Invalid message format");  
    }

  private:

    bool isValidSession(HttpRequest* request) {  
        return request->getSessionAttribute("username") != nullptr;  
    }  
} chatWebSocket;
```

The server accepts WebSocket connections, manages sessions, and broadcasts chat messages.

---

### **8\. Deploying WebSocket Applications**

### **8.1 Apache Configuration for WebSocket**  To deploy a libnavajo WebSocket application behind an Apache proxy:

Enable the necessary Apache modules:

```bash
$ sudo a2enmod proxy
$ sudo a2enmod proxy_http
$ sudo a2enmod proxy_wstunnel
```

In the Apache configuration:

```text
ProxyPass "/chat/wschat" "ws://localhost:8080/wschat"
ProxyPass /chat http://localhost:8080/
ProxyPassReverse /chat http://localhost:8080/
```

Ensure the order of directives to avoid conflicts between WebSocket and HTTP connections.

### **8.2 Nginx Configuration for WebSocket**

Edit the Nginx configuration file (usually located at `/etc/nginx/sites-available/default` or `/etc/nginx/nginx.conf`) to include the following configuration:

```text
# Nginx configuration for WebSocket and HTTP traffic  
server {  
    listen 80;  
    server_name your-domain.com;

    # Proxy WebSocket connections  
    location /wschat {  
        proxy_pass http://localhost:8080/wschat;  
        proxy_http_version 1.1;  
        proxy_set_header Upgrade $http_upgrade;  
        proxy_set_header Connection "Upgrade";  
        proxy_set_header Host $host;  
        proxy_set_header X-Real-IP $remote_addr;  
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;  
        proxy_set_header X-Forwarded-Proto $scheme;  
    }

    # Proxy regular HTTP connections  
    location /chat {  
        proxy_pass http://localhost:8080/;  
        proxy_set_header Host $host;  
        proxy_set_header X-Real-IP $remote_addr;  
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;  
        proxy_set_header X-Forwarded-Proto $scheme;  
    }

    # Redirect HTTP to HTTPS (optional)  
    listen 443 ssl;  
    ssl_certificate /etc/ssl/certs/your-cert.pem;  
    ssl_certificate_key /etc/ssl/private/your-key.pem;

    ssl_protocols TLSv1.2 TLSv1.3;  
    ssl_ciphers HIGH:!aNULL:!MD5;  
}
```

### **8.3 Explanation of Configuration:**

* **WebSocket Proxy (`/wschat`)**:  
  * The `proxy_pass` directive forwards WebSocket connections to your `libnavajo` WebSocket server running on port 8080\.  
  * The headers `Upgrade` and `Connection` are set to ensure WebSocket compatibility.  
* **HTTP Proxy (`/chat`)**:  
  * This location handles regular HTTP requests and forwards them to your `libnavajo` server.  
* **HTTPS Setup** (Optional):  
  * If you have an SSL certificate, you can enable HTTPS by specifying the certificate and key files.
