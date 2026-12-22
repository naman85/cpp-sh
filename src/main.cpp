#include "cppsh/shell.hpp"

#include <iostream>
#include <string_view>

using namespace std;

int main(int argc, char* argv[]) {
    if (argc >= 2) {
        string_view opt(argv[1]);
        if (opt == "-c") {
            if (argc < 3) {
                cerr << "cpp-sh: -c requires a command string\n";
                return 2;
            }
            cppsh::Shell shell(false);
            return shell.run_command(argv[2]);
        }
        if (opt == "-h" || opt == "--help") {
            cout << "Usage: cpp-sh [-c <command>]\n"
                 << "Custom Unix Shell implemented in Modern C++20.\n";
            return 0;
        }
        cerr << "cpp-sh: unknown option: " << opt << '\n';
        return 2;
    }

    cppsh::Shell shell(true);
    return shell.run_repl();
}
