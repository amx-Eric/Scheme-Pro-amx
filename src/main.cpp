#include "Analyzer.h"
#include "Evaluator.h"
#include "Expander.h"
#include "Reader.h"

#include <cctype>
#include <cstdio>
#include <exception>
#include <iostream>
#include <memory>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {
    using namespace Datum_Utility;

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

    bool standard_input_is_interactive()
    {
#ifdef _WIN32
        return _isatty(_fileno(stdin)) != 0;
#else
        return isatty(fileno(stdin)) != 0;
#endif
    }
}

int main()
{
    // Bonus A: proper tail recursion
    const bool interactive = standard_input_is_interactive();

    Frame::CompileEnv compile_environment;
    const auto environment = Evaluator::make_global_environment(compile_environment);
    Expander::Expander expander;
    Reader::CharStream input(std::cin);

    for (;;) {
        if (interactive)
            std::cout << "scheme> " << std::flush;

        if (!skip_trivia(input))
            break;

        if (!interactive)
            std::cout << "scheme> " << std::flush;

        try {
            const Datum source = Reader::read_datum(input);
            const auto expanded = expander.expand_top_level(source);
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

    return 0;
}
