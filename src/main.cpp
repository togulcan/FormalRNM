// SPDX-License-Identifier: MIT
#include "cli.hpp"

#include <iostream>

int main(int argc, char** argv) {
    return formalrnm::runCli(argc, argv, std::cout, std::cerr);
}
