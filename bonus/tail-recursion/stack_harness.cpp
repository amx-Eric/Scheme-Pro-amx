#include <cctype>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

#include "Analyzer.h"
#include "Evaluator.h"
#include "Expander.h"
#include "Reader.h"

namespace {
    using namespace Datum_Utility;

    std::string source_text;

    bool skip_trivia(Reader::CharStream& input)
    {
        while (input.peek() != -1) {
            const int character = input.peek();
            if (std::isspace(static_cast<unsigned char>(character))) {
                input.get();
            } else if (character == ';') {
                while (input.peek() != -1 && input.get() != '\n') {}
            } else {
                return true;
            }
        }
        return false;
    }

    void run_scheme()
    {
        std::istringstream stream(source_text);
        Reader::CharStream input(stream);
        Frame::CompileEnv compile_environment;
        const auto environment = Evaluator::make_global_environment(compile_environment);
        Expander::Expander expander;
        for (;;) {
            if (!skip_trivia(input))
                break;
            try {
                const Datum datum = Reader::read_datum(input);
                const auto expanded = expander.expand_top_level(datum);
                if (!expanded)
                    continue;
                expander.register_aliases(compile_environment);
                const auto ast = Analyzer::analyze(*expanded, compile_environment);
                const Datum value = Evaluator::evaluate(*ast.get(), *environment, true);
                if (value.getType() != Datum_Type::D_Void) {
                    value.base->write(std::cout);
                    std::cout << '\n';
                }
            } catch (const std::exception& error) {
                std::cerr << "error: " << error.what() << '\n';
            }
        }
    }

#ifdef _WIN32
    DWORD WINAPI worker(LPVOID)
    {
        run_scheme();
        return 0;
    }
#endif
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    if (argc < 2) {
        std::cerr << "usage: stack_harness <file.scm> [stack-bytes]\n";
        return 2;
    }
    std::ifstream file(argv[1]);
    std::stringstream buffer;
    buffer << file.rdbuf();
    source_text = buffer.str();
    const unsigned long stack_size = argc > 2 ? std::stoul(argv[2]) : 65536;
    HANDLE thread = CreateThread(nullptr, stack_size, worker, nullptr, 0, nullptr);
    if (!thread) {
        std::cerr << "CreateThread failed\n";
        return 3;
    }
    WaitForSingleObject(thread, INFINITE);
    DWORD code = 0;
    GetExitCodeThread(thread, &code);
    CloseHandle(thread);
    std::cout << "thread_exit=" << code << '\n';
    return 0;
#else
    (void)argc;
    (void)argv;
    std::cerr << "stack_harness is Windows-only\n";
    return 2;
#endif
}
