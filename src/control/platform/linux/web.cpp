#include "web.hpp"
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace shatter::control {
namespace fs = std::filesystem;
namespace {
fs::path settings() {
    const char* config = getenv("XDG_CONFIG_HOME");
    if (config && *config) return fs::path(config) / "shatter/web/access.json";
    const char* home = getenv("HOME");
    if (!home || !*home) throw std::runtime_error("Missing home directory");
    return fs::path(home) / ".config/shatter/web/access.json";
}
}

WebServer::WebServer() {
    try {
        if (fs::exists(settings())) configure("resume");
    } catch (...) { status = "Cannot read web settings"; }
}

void WebServer::stop() {
    if (child <= 0) return;
    kill(child, SIGKILL);
    while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
    child = -1;
}

// Only the local control socket can issue credentials. Read readiness and the
// single-use display value through a private pipe, never argv or the journal.
std::string WebServer::configure(std::string mode) try {
    if (mode == "status" || mode == "info") {
        if (child > 0 && waitpid(child,nullptr,WNOHANG) == child) {
            child = -1;
            status = "Stopped. Re-enable to retry";
        }
        return status + "\n" + (mode == "info" && child > 0 ? details : "");
    }
    std::string login;
    if (auto pos = mode.find(' '); pos != std::string::npos) {
        login = mode.substr(pos+1);
        mode.resize(pos);
    }
    if (mode == "local" || mode == "lan") {
        auto space = login.find(' ');
        if (space == std::string::npos || !space || login.size()-space-1 < 12)
            return "ERR Provide a username and 12+ character password\n";
    }
    if (mode != "rotate" && mode != "local" && mode != "lan" && mode != "resume" && mode != "off")
        return "ERR invalid web mode\n";
    stop();
    status = "Off";
    if (mode == "off") {
        fs::remove(settings());
        return "OK Off\n";
    }
    auto dir = fs::read_symlink("/proc/self/exe").parent_path();
    auto script = (dir / (dir.filename()=="bin" ? "../share/shatter/web/server.py" : "web/server.py")).string();
    int input[2];
    if (pipe2(input, O_CLOEXEC)) return "ERR cannot create credential pipe\n";
    const auto written = write(input[1],login.data(),login.size());
    close(input[1]);
    if (written != static_cast<ssize_t>(login.size())) {
        close(input[0]);
        return "ERR cannot set credentials\n";
    }
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC)) { close(input[0]); return "ERR cannot create web pipe\n"; }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions,input[0],STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
    char python[]="/usr/bin/python3", isolated[]="-I";
    char* args[]{python,isolated,script.data(),mode.data(),nullptr};
    pid_t pid;
    int err = posix_spawn(&pid,python,&actions,nullptr,args,environ);
    posix_spawn_file_actions_destroy(&actions);
    close(input[0]);
    close(pipes[1]);
    std::string line;
    if (!err) {
        child = pid;
        pollfd fd{pipes[0],POLLIN,0};
        char buf[512];
        if (poll(&fd,1,4000)>0) {
            auto n = read(pipes[0],buf,sizeof buf);
            if (n>0) line.assign(buf,n);
        }
    }
    close(pipes[0]);
    if (!line.starts_with("OK ") || !line.ends_with('\n')) {
        stop();
        status = line.starts_with("ERR ") ? line.substr(4,line.size()-5) : "Check Python, aiohttp and web installation";
        return "ERR " + status + "\n";
    }
    std::istringstream ready(line);
    std::string tag, key, fingerprint, ip;
    ready >> tag >> status >> key >> fingerprint;
    details = "https://localhost:8743\n";
    while (ready >> ip) details += "https://" + ip + ":8743\n";
    details += "Certificate SHA-256\n" + fingerprint + "\n";
    return "OK " + status + (mode=="resume" ? "" : " " + key) + "\n";
} catch (...) {
    stop();
    status = "Check web settings permissions";
    return "ERR " + status + "\n";
}
}
