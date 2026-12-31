#include "control/cli.hpp"
#include "control/device_link.hpp"
#ifdef _WIN32
#include "../../companions/windows/link.hpp"
#endif
#include "control/tui.hpp"
#include "control/service.hpp"
#include "control/platform/service.hpp"
#include "mixer/state/store.hpp"
#include "mixer/presentation.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace shatter::control {
namespace {

constexpr std::string_view kUsage =
    "Usage: shatter\n"
    "       shatter start [engine|profile]\n"
    "       shatter restart\n"
    "       shatter status [engine]\n"
    "       shatter health\n"
    "       shatter link browse\n"
    "       shatter link receive <offer>\n"
    "       shatter link send <name> [--encrypt]\n"
#ifndef _WIN32
    "       shatter link peer <name> [--encrypt]\n"
    "       shatter link channels <peer>\n"
    "       shatter link share <peer> <source> <off|route|edit>\n"
    "       shatter link edit <peer> <token> <up|down|mute|unmute>\n"
    "       shatter link list\n"
    "       shatter link stop <name>\n"
    "       shatter link saved\n"
    "       shatter link open <device|name|id>\n"
    "       shatter link forget <device|name|id>\n"
#endif
    "       shatter stop [engine|profile]\n"
    "       shatter list <in|out|all>\n"
    "       shatter meters [channel-selector]\n"
    "       shatter set fader <app|stream|capture|output> <name-or-id> <dB|-inf>\n"
    "       shatter inc fader <app|stream|capture|output> <name-or-id> <delta-dB>\n"
    "       shatter fader status\n"
    "       shatter set gain <app|stream|output> <name-or-id> <decibels>\n"
    "       shatter set gain capture <decibels>\n"
    "       shatter set default show <name>\n"
    "       shatter set mute <app|stream|capture|output> <name-or-id> <on|off>\n"
    "       shatter set capture send <on|off>\n"
    "       shatter rename <app|stream> <old-name> <new-name>\n"
    "       shatter make out <name> [playback|capture]\n"
    "       shatter delete out <name-or-output-id>\n"
    "       shatter assign <output|app|capture|stream> <source-name-or-id> <destination-name-or-id>\n"
    "       shatter unassign <output|app|capture|stream> <source-name-or-id> <destination-name-or-id>\n"
    "       shatter assign app <app-name-or-id> <output-name-or-id>\n"
    "       shatter unassign app <app-name-or-id> <output-name-or-id>\n"
    "       shatter assign <capture|stream> <input-name-or-id> <output-name-or-id>\n"
    "       shatter unassign <capture|stream> <input-name-or-id> <output-name-or-id>\n"
    "       shatter save show <name>\n"
    "       shatter load show <name>\n"
    "       shatter help\n";
constexpr std::string_view kEngineArgument = "--engine";
constexpr std::string_view kStartupBanner = R"( ______     __  __     ______     ______   ______   ______     ______
╱╲  ___╲   ╱╲ ╲_╲ ╲   ╱╲  __ ╲   ╱╲__  _╲ ╱╲__  _╲ ╱╲  ___╲   ╱╲  == ╲
╲ ╲___  ╲  ╲ ╲  __ ╲  ╲ ╲  __ ╲  ╲╱_╱╲ ╲╱ ╲╱_╱╲ ╲╱ ╲ ╲  __╲   ╲ ╲  __<
 ╲╱╲_____╲  ╲ ╲_╲ ╲_╲  ╲ ╲_╲ ╲_╲    ╲ ╲_╲    ╲ ╲_╲  ╲ ╲_____╲  ╲ ╲_╲ ╲_╲
  ╲╱_____╱   ╲╱_╱╲╱_╱   ╲╱_╱╲╱_╱     ╲╱_╱     ╲╱_╱   ╲╱_____╱   ╲╱_╱ ╱_╱
                                                                        )";

// Non-interactive tools such as watch can request the terminal layout too.
unsigned short display_width()
{
    if (const auto* value = std::getenv("SHATTER_COLUMNS")) {
        const std::string_view text(value);
        unsigned short columns = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, columns);
        if (parsed.ec == std::errc{} && parsed.ptr == end) return columns;
    }
    return platform::terminal_width(0);
}

std::string display(std::string_view text)
{
    return mixer::presentation::wrap_text(text, display_width());
}

std::string usage()
{
    const auto width = display_width();
    if (!width || width >= 100) return std::string(kUsage);
    std::istringstream commands{std::string(kUsage)};
    std::string result = display("Usage\n"), command;
    while (std::getline(commands, command)) {
        // Drop the wide layout's seven-character prefix and indent continuations.
        const auto indent = width > 8 ? 2 : 0;
        std::istringstream parts(mixer::presentation::wrap_text(command.substr(7), width - indent));
        std::string part;
        bool first = true;
        while (std::getline(parts, part)) {
            if (!first) result.append(indent, ' ');
            result += part + '\n';
            first = false;
        }
    }
    return result;
}

int print_reply(std::string_view command)
{
    const auto response = request(command);
    if (response.empty()) {
        std::cerr << display("Shatter engine is unavailable; run `shatter start` first.\n");
        return 1;
    }
    const bool failed = response.starts_with("ERR ");
    (failed ? std::cerr : std::cout) << display(response);
    return failed ? 1 : 0;
}

bool is_running()
{
    return shatter::control::request("PING").starts_with("OK running");
}

int start_engine(const char* executable)
{
    if (is_running()) {
        std::cout << "Shatter engine is already running.\n";
        return 0;
    }

    std::string launch_error;
    if (!shatter::control::platform::launch_detached_engine(executable, launch_error)) {
        std::cerr << "Could not start Shatter engine: " << launch_error << '\n';
        return 1;
    }

    for (int attempt = 0; attempt < 400; ++attempt) {
        if (is_running()) {
            const auto width = display_width();
            if (!width || width >= 74) std::cout << kStartupBanner << '\n';
            std::cout << display("Shatter engine started.\n");
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    std::cerr << "Shatter engine did not become ready. Check that its control transport can start.\n";
    return 1;
}

int restart_engine(const char* executable)
{
    const std::string response = shatter::control::request("STOP");
    if (response.starts_with("OK stopping")) {
        bool stopped = false;
        for (int attempt = 0; attempt < 400; ++attempt) {
            if (!is_running()) {
                stopped = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!stopped) {
            std::cerr << "Shatter engine did not stop; restart aborted.\n";
            return 1;
        }
        std::cout << "Shatter engine stopped.\n";
    }
    return start_engine(executable);
}


} // namespace

int run_engine()
{
    try {
        for (;;) {
            const int result = shatter::control::run_service();
            if (result != restart_requested_exit) return result;
            std::string error;
            if (platform::restart_current_engine(error)) return 0;
            // Keep automatic recovery available if process replacement fails.
            std::cerr << "Shatter could not relaunch: " << error << "; restarting the service in place\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "Shatter engine: " << error.what() << '\n';
        return 1;
    }
}

int run_cli(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == kEngineArgument) {
        return run_engine();
    }
    if (argc == 1 && interactive_terminal()) {
        try {
            return run_tui(request, [&] {
                std::string error;
                if (!platform::launch_detached_engine(argv[0], error))
                    throw std::runtime_error("Could not start Shatter engine: " + error);
            });
        } catch (const std::exception& error) {
            std::cerr << "Shatter terminal: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 1 || (argc == 2 && std::string_view(argv[1]) == "help")) {
        std::cout << usage();
        return 0;
    }

    // Normalize the action/target CLI to the existing command handlers below.
    // The dashed spellings remain accepted as compatibility aliases.
    std::vector<std::string> normalized{argv[0]};
    const auto arg = [argc, argv](int index) -> std::string_view {
        return index < argc ? std::string_view(argv[index]) : std::string_view{};
    };
    if (arg(1) == "list" && argc == 3) {
        const std::string_view listing = arg(2);
        if (listing == "in") normalized.emplace_back("--list-in");
        else if (listing == "out") normalized.emplace_back("--list-out");
        else if (listing == "all") normalized.emplace_back("--list-all");
    } else if (arg(1) == "meters" && (argc == 2 || argc == 3)) {
        normalized.emplace_back("--meters");
        if (argc == 3) normalized.emplace_back(argv[2]);
    } else if (arg(1) == "fader" && arg(2) == "status" && argc == 3) {
        normalized.emplace_back("--fader-status");
    } else if (arg(1) == "health" && argc == 2) {
        normalized.emplace_back("--engine-health");
    } else if (arg(1) == "set" && arg(2) == "fader" && argc == 6) {
        normalized.emplace_back("--set-fader");
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
        normalized.emplace_back(argv[5]);
    } else if (arg(1) == "inc" && arg(2) == "fader" && argc == 6) {
        normalized.emplace_back("--inc-fader");
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
        normalized.emplace_back(argv[5]);
    } else if ((arg(1) == "start" || arg(1) == "stop") && argc == 3 && arg(2) == "profile") {
        normalized.emplace_back(arg(1) == "start" ? "--profile-start" : "--profile-stop");
    } else if ((arg(1) == "start" || arg(1) == "stop" || arg(1) == "status") &&
               argc == 3 && arg(2) == "engine") {
        normalized.emplace_back(arg(1));
    } else if (arg(1) == "set" && arg(2) == "gain" && arg(3) == "capture" && argc == 5) {
        normalized.emplace_back("--set-capture-gain");
        normalized.emplace_back(argv[4]);
    } else if (arg(1) == "set" && arg(2) == "mute" && argc == 6) {
        normalized.emplace_back("--set-mute");
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
        normalized.emplace_back(argv[5]);
    } else if (arg(1) == "set" && arg(2) == "default" && arg(3) == "show" && argc == 5) {
        normalized.emplace_back("--set-default-show");
        normalized.emplace_back(argv[4]);
    } else if (arg(1) == "set" && arg(2) == "gain" && argc == 6) {
        if (arg(3) == "app" || arg(3) == "stream" || arg(3) == "output") {
            normalized.emplace_back("--set-gain");
            normalized.emplace_back(argv[3]);
            normalized.emplace_back(argv[4]);
            normalized.emplace_back(argv[5]);
        }
    } else if (arg(1) == "set" && arg(2) == "capture" && argc == 5) {
        if (arg(3) == "source") {
            normalized.emplace_back("--set-capture-source");
            normalized.emplace_back(argv[4]);
        } else if (arg(3) == "send") {
            normalized.emplace_back("--set-capture-send");
            normalized.emplace_back(argv[4]);
        }
    } else if (arg(1) == "rename" && argc == 5) {
        normalized.emplace_back("--rename");
        normalized.emplace_back(argv[2]);
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
    } else if (arg(1) == "make" && arg(2) == "out" && (argc == 4 || argc == 5)) {
        normalized.emplace_back("--make-out");
        normalized.emplace_back(argv[3]);
        if (argc == 5) normalized.emplace_back(argv[4]);
    } else if (arg(1) == "delete" && arg(2) == "out" && argc == 4) {
        normalized.emplace_back("--delete-out");
        normalized.emplace_back(argv[3]);
    } else if ((arg(1) == "assign" || arg(1) == "unassign") && argc == 5 &&
               (arg(2) == "out" || arg(2) == "output")) {
        normalized.emplace_back(arg(1) == "assign" ? "--assign-output" : "--unassign-output");
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
    } else if ((arg(1) == "assign" || arg(1) == "unassign") && argc == 5 && arg(2) == "app") {
        normalized.emplace_back(arg(1) == "assign" ? "--assign-app-output" : "--unassign-app-output");
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
    } else if ((arg(1) == "assign" || arg(1) == "unassign") && argc == 5 &&
               (arg(2) == "capture" || arg(2) == "stream")) {
        normalized.emplace_back(arg(1) == "assign" ? "--assign-input-output" : "--unassign-input-output");
        normalized.emplace_back(argv[2]);
        normalized.emplace_back(argv[3]);
        normalized.emplace_back(argv[4]);
    } else if ((arg(1) == "save" || arg(1) == "load") && argc == 4 && arg(2) == "show") {
        normalized.emplace_back(arg(1) == "save" ? "--config-save" : "--config-load");
        normalized.emplace_back(argv[3]);
    }
    if (normalized.size() > 1) {
        std::vector<char*> normalized_argv;
        normalized_argv.reserve(normalized.size());
        for (std::string& value : normalized) normalized_argv.push_back(value.data());
        return run_cli(static_cast<int>(normalized_argv.size()), normalized_argv.data());
    }

    try {
        if (arg(1) == "link") {
            std::string command;
            for (int i = 2; i < argc; ++i) {
                const bool device = i == 3 && argc == 4 && (arg(2) == "open" || arg(2) == "forget");
                if (arg(i).empty() || arg(i).find_first_of(device ? "\t\r\n" : " \t\r\n") != std::string_view::npos) {
                    std::cerr << "Link arguments must be single words.\n";
                    return 1;
                }
                if (i > 2) command += ' ';
                command += arg(i);
            }
            if (argc == 4 && arg(2) == "receive" && shatter::link::valid_offer(std::string(arg(3)))) {
                std::cerr << (shatter::link::encrypted_offer(std::string(arg(3))) ? "Encrypted" : "Unencrypted")
                          << " link. Eight-digit code: ";
                std::string code;
                if (!std::getline(std::cin, code) || !shatter::link::valid_code(code)) return 1;
                command += " " + code;
            } else if (arg(2) == "receive") {
                std::cerr << "Use shatter link receive <offer> from shatter link browse.\n";
                return 1;
            }
            mixer::DeviceLink link;
            std::string error;
            if (!parse_link(command, link, error) || command.size() > 128) {
                std::cerr << error << '\n';
                return 1;
            }
#ifdef _WIN32
            return shatter::link::run_windows_link(link);
#else
            if (link.action == mixer::DeviceLink::Action::browse) {
                request("LINK browse");
                std::this_thread::sleep_for(std::chrono::milliseconds(950));
            }
            if (link.action == mixer::DeviceLink::Action::saved) {
                request("LINK saved"); // Ask who is there, then give them time to answer.
                std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            }
            return print_reply("LINK " + command);
#endif
        }
        if (argc == 3 && std::string_view(argv[1]) == "--set-default-show") {
            shatter::mixer::state::Store store;
            std::string error;
            if (!store.set_default_show(argv[2], error)) {
                std::cerr << "Could not set default show: " << error << '\n';
                return 1;
            }
            std::cout << "Default show set to '" << argv[2] << "' for the next engine start.\n";
            return 0;
        }
        if ((argc == 3 || (argc == 4 && std::string_view(argv[1]) == "--make-out")) &&
            (std::string_view(argv[1]) == "--make-out" || std::string_view(argv[1]) == "--delete-out")) {
            std::ostringstream command;
            command << (std::string_view(argv[1]) == "--make-out" ? "OUTPUT-MAKE " : "OUTPUT-DELETE ")
                    << std::quoted(argv[2]);
            if (argc == 4) command << ' ' << argv[3];
            return print_reply(command.str());
        }
        if (argc == 4 && (std::string_view(argv[1]) == "--assign-output" ||
                          std::string_view(argv[1]) == "--unassign-output" ||
                          std::string_view(argv[1]) == "--assign-app-output" ||
                          std::string_view(argv[1]) == "--unassign-app-output")) {
            const std::string_view action(argv[1]);
            const bool output_sink = action == "--assign-output" || action == "--unassign-output";
            const bool assigned = action == "--assign-output" || action == "--assign-app-output";
            std::ostringstream command;
            if (output_sink) command << (assigned ? "OUTPUT-DEVICE-ASSIGN " : "OUTPUT-DEVICE-UNASSIGN ");
            else command << (assigned ? "APP-OUTPUT-ASSIGN " : "APP-OUTPUT-UNASSIGN ");
            command << std::quoted(argv[2]) << ' ' << std::quoted(argv[3]);
            return print_reply(command.str());
        }
        if (argc == 5 && (std::string_view(argv[1]) == "--assign-input-output" ||
                          std::string_view(argv[1]) == "--unassign-input-output")) {
            const bool assigned = std::string_view(argv[1]) == "--assign-input-output";
            std::ostringstream command;
            command << (assigned ? "INPUT-OUTPUT-ASSIGN " : "INPUT-OUTPUT-UNASSIGN ")
                    << std::quoted(argv[2]) << ' ' << std::quoted(argv[3]) << ' ' << std::quoted(argv[4]);
            return print_reply(command.str());
        }
        if (argc == 2) {
            const std::string_view command(argv[1]);
            std::string_view request_command;
            std::string dynamic_command;
            const auto width = display_width();
            if (command == "--fader-status") {
                dynamic_command = width ? "FADER-STATUS " + std::to_string(width) : "FADER-STATUS";
                request_command = dynamic_command;
            } else if (command == "--list-in" || command == "--list-out" || command == "--list-all") {
                const std::string_view list_command = command == "--list-in" ? "LIST-IN "
                    : command == "--list-out" ? "LIST-OUT " : "LIST-ALL ";
                dynamic_command = std::string(list_command) + std::to_string(width);
                request_command = dynamic_command;
            } else if (command == "--meters") {
                dynamic_command = width ? "METERS-WIDTH " + std::to_string(width) + " \"\"" : "METERS";
                request_command = dynamic_command;
            } else if (command == "--profile-start") {
                request_command = "PROFILE-START";
            } else if (command == "--profile-stop") {
                request_command = "PROFILE-STOP";
            }
            if (!request_command.empty()) {
                return print_reply(request_command);
            }
        }

        if (argc == 3 && std::string_view(argv[1]) == "--meters") {
            std::ostringstream command;
            if (const auto width = display_width()) command << "METERS-WIDTH " << width << ' ';
            else command << "METERS ";
            command << std::quoted(argv[2]);
            return print_reply(command.str());
        }

        if (argc == 3 && (std::string_view(argv[1]) == "--config-save" ||
                          std::string_view(argv[1]) == "--config-load")) {
            std::ostringstream command;
            command << (std::string_view(argv[1]) == "--config-save" ? "CONFIG-SAVE " : "CONFIG-LOAD ")
                    << std::quoted(argv[2]);
            return print_reply(command.str());
        }

        if (argc == 5 && std::string_view(argv[1]) == "--set-gain") {
            const std::string_view scope(argv[2]);
            if (scope != "app" && scope != "stream" && scope != "output") {
                std::cerr << "Gain scope must be app, stream, or output.\n";
                return 2;
            }
            float decibels = 0.0F;
            const std::string_view value(argv[4]);
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), decibels);
            if (error != std::errc{} || end != value.data() + value.size()) {
                std::cerr << "Gain must be a number in dB.\n";
                return 2;
            }
            std::ostringstream command_builder;
            command_builder << "GAIN " << (scope == "app" ? "APP " : scope == "stream" ? "STREAM " : "OUTPUT ")
                            << std::quoted(argv[3]) << ' ' << std::to_string(decibels);
            const std::string command = command_builder.str();
            return print_reply(command);
        }

        if (argc == 5 && (std::string_view(argv[1]) == "--set-fader" ||
                          std::string_view(argv[1]) == "--inc-fader")) {
            const bool relative = std::string_view(argv[1]) == "--inc-fader";
            const std::string_view scope(argv[2]);
            const std::string_view amount(argv[4]);
            if (scope != "app" && scope != "stream" && scope != "capture" && scope != "output") {
                std::cerr << "Fader scope must be app, stream, capture, or output.\n";
                return 2;
            }
            std::string value = "-inf";
            if (relative || amount != "-inf") {
                std::string_view numeric = amount;
                if (numeric.starts_with('+')) numeric.remove_prefix(1);
                float decibels = 0.0F;
                const auto [end, error] = std::from_chars(numeric.data(), numeric.data() + numeric.size(), decibels);
                if (numeric.empty() || error != std::errc{} || end != numeric.data() + numeric.size() ||
                    !std::isfinite(decibels)) {
                    std::cerr << (relative ? "Fader increment must be a finite number of dB.\n"
                                           : "Fader level must be a finite number of dB or -inf.\n");
                    return 2;
                }
                value = std::to_string(decibels);
            }
            std::ostringstream command_builder;
            command_builder << (relative ? "FADER-INC " : "FADER-SET ")
                            << scope << ' ' << std::quoted(argv[3]) << ' ' << value;
            return print_reply(command_builder.str());
        }

        if (argc == 5 && std::string_view(argv[1]) == "--set-mute") {
            const std::string_view scope(argv[2]);
            const std::string_view value(argv[4]);
            if ((scope != "app" && scope != "stream" && scope != "capture" && scope != "output") ||
                (value != "on" && value != "off")) {
                std::cerr << "Usage: shatter --set-mute <app|stream|capture|output> <id> <on|off>\n";
                return 2;
            }
            std::ostringstream command_builder;
            command_builder << "MUTE " << (scope == "app" ? "APP " : scope == "stream" ? "STREAM " :
                                            scope == "capture" ? "CAPTURE " : "OUTPUT ")
                            << std::quoted(argv[3]) << ' ' << value;
            const std::string command = command_builder.str();
            return print_reply(command);
        }

        if (argc == 5 && std::string_view(argv[1]) == "--rename") {
            const std::string_view scope(argv[2]);
            if (scope != "app" && scope != "stream") {
                std::cerr << "Rename scope must be app or stream.\n";
                return 2;
            }
            std::ostringstream command_builder;
            command_builder << "RENAME " << (scope == "app" ? "APP " : "STREAM ")
                            << std::quoted(argv[3]) << ' ' << std::quoted(argv[4]);
            return print_reply(command_builder.str());
        }

        if (argc == 3 && std::string_view(argv[1]) == "--set-capture-source") {
            return print_reply("CAPTURE-SOURCE " + std::string(argv[2]));
        }

        if (argc == 3 && std::string_view(argv[1]) == "--set-capture-gain") {
            float decibels = 0.0F;
            const std::string_view value(argv[2]);
            const auto [end, parse_error] = std::from_chars(value.data(), value.data() + value.size(), decibels);
            if (parse_error != std::errc{} || end != value.data() + value.size()) {
                std::cerr << "Capture gain must be a number in dB.\n";
                return 2;
            }
            return print_reply("CAPTURE-GAIN " + std::to_string(decibels));
        }

        if (argc == 3 && std::string_view(argv[1]) == "--set-capture-send") {
            const std::string_view value(argv[2]);
            if (value != "on" && value != "off") {
                std::cerr << "Usage: shatter --set-capture-send <on|off>\n";
                return 2;
            }
            return print_reply("CAPTURE-SEND " + std::string(value));
        }

        if (argc == 2 && std::string_view(argv[1]) == "--engine-health") {
            return print_reply("HEALTH");
        }

        if (argc != 2) {
            std::cerr << usage();
            return 2;
        }

        const std::string_view command(argv[1]);
        if (command == "start") {
            return start_engine(argv[0]);
        }
        if (command == "restart") {
            return restart_engine(argv[0]);
        }
        if (command == "status") {
            const std::string response = shatter::control::request("STATUS");
            if (response.starts_with("OK running audio-ready")) {
                std::cout << display("Shatter engine is running; audio backend is ready.\n");
                const auto newline = response.find('\n');
                if (newline != std::string::npos) std::cout << display(response.substr(newline + 1));
            } else if (response.starts_with("OK running audio-unavailable:")) {
                std::cout << display("Shatter engine is running; " + response.substr(std::string("OK running ").size()));
            } else {
                std::cout << "Shatter engine is stopped.\n";
            }
            return 0;
        }
        if (command == "stop") {
            const std::string response = shatter::control::request("STOP");
            if (!response.starts_with("OK stopping")) {
                std::cout << "Shatter engine is already stopped.\n";
                return 0;
            }
            std::cout << "Shatter engine stopped.\n";
            return 0;
        }
    } catch (const std::exception& error) {
        std::cerr << "shatter: " << error.what() << '\n';
        return 1;
    }

    std::cerr << usage();
    return 2;
}

} // namespace shatter::control
