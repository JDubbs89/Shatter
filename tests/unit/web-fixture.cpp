#include "control/platform/linux/web.hpp"
#include <iostream>
int main() {
    shatter::control::WebServer web;
    for (std::string input; std::getline(std::cin,input);)
        std::cout << web.configure(input) << std::flush;
}
