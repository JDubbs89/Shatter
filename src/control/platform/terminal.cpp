#include "control/platform/terminal.hpp"
#include "control/tui.hpp"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace shatter::control {

bool interactive_terminal() noexcept
{
#ifdef _WIN32
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) &&
           GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
#else
    const auto* term = std::getenv("TERM");
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && (!term || std::string_view(term) != "dumb");
#endif
}

namespace platform {
namespace {
volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) { interrupted = 1; }
}

struct Terminal::State {
    using Handler = void (*)(int);
    Handler prior_int, prior_term;
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD input_mode{}, output_mode{};
    UINT code_page = GetConsoleOutputCP();
#else
    termios original{};
    Handler prior_hup;
#endif
};

Terminal::Terminal() : state_(std::make_unique<State>())
{
    auto& s = *state_;
#ifdef _WIN32
    if (!GetConsoleMode(s.input, &s.input_mode) || !GetConsoleMode(s.output, &s.output_mode) ||
        !SetConsoleMode(s.output, s.output_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        throw std::runtime_error("This console does not support terminal controls");
    if (!SetConsoleMode(s.input, ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS)) {
        SetConsoleMode(s.output, s.output_mode);
        throw std::runtime_error("Cannot read console keys");
    }
    SetConsoleOutputCP(CP_UTF8);
#else
    if (tcgetattr(STDIN_FILENO, &s.original) < 0) throw std::runtime_error("Cannot read terminal mode");
    auto raw = s.original;
    raw.c_lflag &= ~(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_iflag &= ~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) throw std::runtime_error("Cannot set terminal mode");
    s.prior_hup = std::signal(SIGHUP, interrupt);
#endif
    interrupted = 0;
    s.prior_int = std::signal(SIGINT, interrupt);
    s.prior_term = std::signal(SIGTERM, interrupt);
    std::cout << "\033[?1049h\033[?25l\033[2J" << std::flush;
}

Terminal::~Terminal()
{
    auto& s = *state_;
    std::cout << "\033[0m\033[?25h\033[?1049l" << std::flush;
#ifdef _WIN32
    SetConsoleMode(s.input, s.input_mode);
    SetConsoleMode(s.output, s.output_mode);
    SetConsoleOutputCP(s.code_page);
#else
    tcsetattr(STDIN_FILENO, TCSANOW, &s.original);
    std::signal(SIGHUP, s.prior_hup);
#endif
    std::signal(SIGINT, s.prior_int);
    std::signal(SIGTERM, s.prior_term);
}

std::pair<int, int> Terminal::size() const noexcept
{
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(state_->output, &info))
        return {info.srWindow.Right - info.srWindow.Left + 1, info.srWindow.Bottom - info.srWindow.Top + 1};
#else
    winsize size{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col && size.ws_row)
        return {size.ws_col, size.ws_row};
#endif
    return {80, 24};
}

int Terminal::read_key(int timeout_ms, bool editing) const
{
    if (interrupted) return 3;
#ifdef _WIN32
    if (WaitForSingleObject(state_->input, timeout_ms) == WAIT_TIMEOUT) return 0;
    INPUT_RECORD event{};
    DWORD count{};
    if (!ReadConsoleInputW(state_->input, &event, 1, &count)) return 3;
    if (!count || event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) return 0;
    const auto& key = event.Event.KeyEvent;
    if (editing) return key.uChar.UnicodeChar <= 127 ? key.uChar.UnicodeChar : 0;
    switch (key.wVirtualKeyCode) {
    case VK_UP: return 'k';
    case VK_DOWN: return 'j';
    case VK_LEFT: return '-';
    case VK_RIGHT: return '+';
    case VK_PRIOR: return 'u';
    case VK_NEXT: return 'd';
    case VK_HOME: return 'g';
    case VK_END: return 'G';
    default: return key.uChar.UnicodeChar;
    }
#else
    const auto read_byte = [](int timeout) -> int {
        pollfd input{STDIN_FILENO, POLLIN, 0};
        const auto result = poll(&input, 1, timeout);
        if (!result || (result < 0 && errno == EINTR)) return 0;
        unsigned char c;
        if (result < 0 || read(STDIN_FILENO, &c, 1) != 1) return 3;
        return c;
    };
    const int key = read_byte(timeout_ms);
    if (key != 27) return key;
    const int prefix = read_byte(25);
    if (!prefix) return 27;
    if (prefix != '[' && prefix != 'O') return 0;
    int code = read_byte(25);
    const int first = code;
    for (int i = 0; i < 12 && code >= 32 && code < 64; ++i) code = read_byte(25);
    if (editing) return 0;
    switch (code) {
    case 'A': return 'k';
    case 'B': return 'j';
    case 'C': return '+';
    case 'D': return '-';
    case 'H': return 'g';
    case 'F': return 'G';
    case 'Z': return '[';
    case '~': return first == '5' ? 'u' : first == '6' ? 'd' : 0;
    default: return 0;
    }
#endif
}
} // namespace platform
} // namespace shatter::control
