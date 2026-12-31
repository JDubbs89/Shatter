#pragma once
#include <string>
#include <sys/types.h>

namespace shatter::control {
class WebServer {
    pid_t child = -1;
    std::string status = "Off", details;
    void stop();
public:
    WebServer();
    ~WebServer() { stop(); }
    std::string configure(std::string mode);
};
}
