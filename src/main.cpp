// SPDX-License-Identifier: MIT
#include "cli.hpp"

#include <iostream>

int main(int argc, char** argv) {
    return formalrnm::CliRunner(std::cout, std::cerr).run(argc, argv);
}
