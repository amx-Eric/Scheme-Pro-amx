#include "Reader.h"
#include "Exception.h"

#include <cctype>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Small helpers shared by the Reader implementation.
//   * make_*   : Datum construction shortcuts (Datum owns a shared_ptr)
//   * at_line  : diagnostic suffix, e.g. " (line 3)"
//   * digit_value : numeric value of a digit in a given radix
// ---------------------------------------------------------------------------
namespace {
    using namespace Datum_Utility;

    [[nodiscard]] std::string at_line(const Reader::CharStream& stream)
    {
        return " (line " + std::to_string(stream.line()) + ")";
    }

    [[nodiscard]] Datum make_nil()
    {
        return Datum(NilAccessor::nil_datum());
    }

    [[nodiscard]] Datum make_integer(int value)
    {
        return Datum(new IntegerDatum(value));
    }

    [[nodiscard]] Datum make_rational(int numerator, int denominator)
    {
        return Datum(new RationalNumberDatum({numerator, denominator}));
    }

    [[nodiscard]] Datum make_boolean(bool value)
    {
        return Datum(new BooleanDatum(value));
    }

    [[nodiscard]] Datum make_character(char value)
    {
        return Datum(new CharacterDatum(value));
    }

    [[nodiscard]] Datum make_string(std::string value)
    {
        return Datum(new StringDatum(std::move(value)));
    }

    [[nodiscard]] Datum make_symbol(std::string value)
    {
        return Datum(new SymbolDatum(std::move(value)));
    }

    [[nodiscard]] Datum make_pair(Datum car, Datum cdr)
    {
        return Datum(new PairDatum({std::move(car), std::move(cdr)}));
    }

    // Right fold: (a b c) => Pair(a, Pair(b, Pair(c, tail))).
    [[nodiscard]] Datum make_list(const std::vector<Datum>& elements, Datum tail)
    {
        Datum result = std::move(tail);
        for (auto it = elements.rbegin(); it != elements.rend(); ++it)
            result = make_pair(*it, result);
        return result;
    }

    [[nodiscard]] int digit_value(char ch)
    {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        return ch - 'A' + 10;
    }

    // Turn a validated number token into the corresponding Datum.
    [[nodiscard]] Datum datum_from_number(const std::variant<int, std::pair<int, int>>& number)
    {
        if (const auto* integer = std::get_if<int>(&number))
            return make_integer(*integer);
        const auto& rational = std::get<std::pair<int, int>>(number);
        return make_rational(rational.first, rational.second);
    }
}

namespace Lexer {
    bool CharSets::is_digit(char ch)
    {
        return ch >= '0' && ch <= '9';
    }

    bool CharSets::is_hex_digit(char ch)
    {
        return is_digit(ch) || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
    }

    bool CharSets::is_initial(char ch)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalpha(c)) return true;
        switch (ch) {
            case '!': case '$': case '%': case '&': case '*': case '/':
            case ':': case '<': case '=': case '>': case '?': case '^':
            case '_': case '~':
                return true;
            default:
                return false;
        }
    }

    bool CharSets::is_special_subsequent(char ch)
    {
        return ch == '+' || ch == '-' || ch == '.' || ch == '@';
    }

    bool CharSets::is_peculiar_identifier(char ch)
    {
        return ch == '+' || ch == '-';
    }

    // Token terminators.  OurScheme's DELIM rule (revised 2026-12) is:
    //   EOF | WHITESPACE | '(' | ')' | '"' | ';' | '\''
    // EOF is handled by the caller (peek() == -1), everything else lives here.
    bool CharSets::is_delimiter(char ch)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        return std::isspace(c) || ch == ';' || ch == '(' || ch == ')' ||
               ch == '"' || ch == '\'';
    }

    bool digit_check(size_t radix, char ch)
    {
        switch (radix) {
            case 2:  return ch == '0' || ch == '1';
            case 8:  return ch >= '0' && ch <= '7';
            case 10: return CharSets::is_digit(ch);
            case 16: return CharSets::is_hex_digit(ch);
            default: return false;
        }
    }

    bool validSymbol(const std::string& symbol)
    {
        if (symbol == "+" || symbol == "-" || symbol == "...")
            return true;
        if (symbol.empty() || !CharSets::is_initial(symbol.front()))
            return false;
        for (std::size_t i = 1; i < symbol.size(); ++i) {
            const char ch = symbol[i];
            if (!CharSets::is_initial(ch) && !CharSets::is_digit(ch) &&
                !CharSets::is_special_subsequent(ch))
                return false;
        }
        return true;
    }

    std::optional<std::variant<int, std::pair<int, int>>>
    validNumber(const std::string& text)
    {
        if (text.empty()) return std::nullopt;

        std::size_t position = 0;
        int radix = 10;
        if (text[position] == '#') {
            if (position + 1 >= text.size()) return std::nullopt;
            switch (text[position + 1]) {
                case 'b': radix = 2;  break;
                case 'o': radix = 8;  break;
                case 'd': radix = 10; break;
                case 'x': radix = 16; break;
                default:  return std::nullopt;
            }
            position += 2;
        }

        bool negative = false;
        if (position < text.size() && (text[position] == '+' || text[position] == '-')) {
            negative = text[position] == '-';
            ++position;
        }

        const std::size_t numerator_begin = position;
        while (position < text.size() && digit_check(radix, text[position]))
            ++position;
        if (position == numerator_begin) return std::nullopt;   // empty digit body
        const std::string numerator_text = text.substr(numerator_begin,
                                                       position - numerator_begin);

        bool is_rational = false;
        std::string denominator_text;
        if (position < text.size() && text[position] == '/') {
            is_rational = true;
            ++position;
            const std::size_t denominator_begin = position;
            while (position < text.size() && digit_check(radix, text[position]))
                ++position;
            if (position == denominator_begin) return std::nullopt;
            denominator_text = text.substr(denominator_begin,
                                           position - denominator_begin);
        }
        if (position != text.size()) return std::nullopt;       // junk such as "12abc"

        // Accumulate in long long and reject anything that cannot fit in int.
        const auto parse_digits = [radix](const std::string& digits,
                                          long long limit) -> std::optional<long long> {
            long long value = 0;
            for (const char ch : digits) {
                value = value * radix + digit_value(ch);
                if (value > limit) return std::nullopt;
            }
            return value;
        };

        constexpr long long kIntMax = std::numeric_limits<int>::max();
        constexpr long long kIntMinMagnitude = kIntMax + 1;
        const auto numerator = parse_digits(numerator_text,
                                            negative ? kIntMinMagnitude : kIntMax);
        if (!numerator) return std::nullopt;

        if (!is_rational) {
            const long long value = negative ? -*numerator : *numerator;
            return static_cast<int>(value);
        }

        const auto denominator = parse_digits(denominator_text, kIntMax);
        if (!denominator || *denominator == 0) return std::nullopt;

        long long value = negative ? -*numerator : *numerator;
        long long divisor = static_cast<long long>(*denominator);

        // OurScheme requires rational literals to be stored in lowest terms:
        // 6/8 -> 3/4, -6/4 -> -3/2.  gcd works on magnitudes; the sign stays
        // on the numerator because the denominator is an unsigned digit string.
        const long long common = std::gcd(value < 0 ? -value : value, divisor);
        value /= common;
        divisor /= common;

        if (divisor == 1) return static_cast<int>(value);          // 4/2 -> 2
        return std::make_pair(static_cast<int>(value), static_cast<int>(divisor));
    }
}

namespace Reader {
    namespace {
        using SchemeException::Invalid_Token;
        using SchemeException::Reading_Error;
        using SchemeException::Unexpected_Token;

        Datum read_list(CharStream& stream);
        Datum read_string(CharStream& stream);
        Datum read_character(CharStream& stream);

        void skip_trivia(CharStream& stream)
        {
            for (;;) {
                const int character = stream.peek();
                if (character == -1) return;
                const unsigned char c = static_cast<unsigned char>(character);
                if (std::isspace(c)) {
                    stream.get();
                } else if (character == ';') {
                    while (stream.peek() != -1 && stream.get() != '\n') {}
                } else {
                    return;
                }
            }
        }

        // Read a token: every character up to (but excluding) the next delimiter.
        std::string read_token(CharStream& stream)
        {
            std::string token;
            while (stream.peek() != -1) {
                const auto character = static_cast<char>(stream.peek());
                if (Lexer::CharSets::is_delimiter(character)) break;
                token.push_back(static_cast<char>(stream.get()));
            }
            return token;
        }

        Datum read_atom(CharStream& stream)
        {
            const std::string token = read_token(stream);
            if (token.empty())
                throw Invalid_Token("empty token" + at_line(stream));

            if (const auto number = Lexer::validNumber(token))
                return datum_from_number(*number);

            if (Lexer::validSymbol(token))
                return make_symbol(token);

            throw Invalid_Token("invalid token '" + token + "'" + at_line(stream));
        }

        Datum read_quoted(CharStream& stream)
        {
            const Datum quoted = read_datum(stream);
            return make_list({make_symbol("quote"), quoted}, make_nil());
        }

        Datum read_list(CharStream& stream)
        {
            std::vector<Datum> elements;
            for (;;) {
                skip_trivia(stream);
                const int character = stream.peek();
                if (character == -1)
                    throw Reading_Error("unterminated list" + at_line(stream));
                if (character == ')') {
                    stream.get();
                    return make_list(elements, make_nil());
                }
                if (character == '.') {
                    stream.get();
                    const int next = stream.peek();
                    const bool dotted_separator =
                        next == -1 || Lexer::CharSets::is_delimiter(static_cast<char>(next));
                    if (!dotted_separator) {
                        // A token that merely starts with '.', e.g. "...".
                        const std::string token = "." + read_token(stream);
                        if (Lexer::validSymbol(token)) {
                            elements.push_back(make_symbol(token));
                            continue;
                        }
                        throw Invalid_Token("invalid token '" + token + "'" +
                                            at_line(stream));
                    }
                    if (elements.empty())
                        throw Unexpected_Token("'.' before any list element" +
                                               at_line(stream));
                    skip_trivia(stream);
                    if (stream.peek() == -1)
                        throw Reading_Error("unterminated dotted list" +
                                            at_line(stream));
                    if (stream.peek() == ')')
                        throw Unexpected_Token("missing datum after '.'" +
                                               at_line(stream));
                    Datum tail = read_datum(stream);
                    skip_trivia(stream);
                    if (stream.peek() != ')')
                        throw Unexpected_Token(
                            "dotted list must end with ')', found stray datum" +
                            at_line(stream));
                    stream.get();
                    return make_list(elements, std::move(tail));
                }
                elements.push_back(read_datum(stream));
            }
        }

        Datum read_string(CharStream& stream)
        {
            std::string contents;
            for (;;) {
                const int character = stream.get();
                if (character == -1)
                    throw Reading_Error("unterminated string" + at_line(stream));
                if (character == '"') break;
                if (character != '\\') {
                    contents.push_back(static_cast<char>(character));
                    continue;
                }
                const int escaped = stream.get();
                if (escaped == -1)
                    throw Reading_Error("escape at end of input" + at_line(stream));
                switch (escaped) {
                    case 'n': contents.push_back('\n'); break;
                    case 't': contents.push_back('\t'); break;
                    case '\\': contents.push_back('\\'); break;
                    case '"': contents.push_back('"'); break;
                    default:
                        throw Invalid_Token(std::string("invalid string escape '\\") +
                                            static_cast<char>(escaped) + "'" +
                                            at_line(stream));
                }
            }
            return make_string(std::move(contents));
        }

        Datum read_character(CharStream& stream)
        {
            const int character = stream.get();
            if (character == -1)
                throw Reading_Error("missing character after #\\" + at_line(stream));
            const int next = stream.peek();
            if (next != -1 && !Lexer::CharSets::is_delimiter(static_cast<char>(next)))
                throw Invalid_Token("character literal must denote exactly one character" +
                                    at_line(stream));
            return make_character(static_cast<char>(character));
        }

        Datum read_sharp(CharStream& stream)
        {
            const int character = stream.peek();
            if (character == -1)
                throw Invalid_Token("'#' at end of input" + at_line(stream));

            if (character == 't' || character == 'f') {
                stream.get();
                const int next = stream.peek();
                if (next != -1 &&
                    !Lexer::CharSets::is_delimiter(static_cast<char>(next)))
                    throw Invalid_Token("boolean literal must end at a delimiter" +
                                        at_line(stream));
                return make_boolean(character == 't');
            }

            if (character == '\\') {
                stream.get();
                return read_character(stream);
            }

            if (character == 'b' || character == 'o' || character == 'd' ||
                character == 'x') {
                std::string token = "#";
                token.push_back(static_cast<char>(stream.get()));
                token += read_token(stream);
                if (const auto number = Lexer::validNumber(token))
                    return datum_from_number(*number);
                throw Invalid_Token("invalid number literal '" + token + "'" +
                                    at_line(stream));
            }

            throw Invalid_Token("unsupported '#' literal" + at_line(stream));
        }
    }

    CharStream::CharStream(std::istream& input) : in_(input) {}

    int CharStream::peek() const
    {
        return in_.peek();
    }

    int CharStream::get()
    {
        const int character = in_.get();
        if (character == '\n') ++line_;
        return character;
    }

    Datum read_datum(CharStream& stream)
    {
        skip_trivia(stream);
        const int character = stream.peek();
        if (character == -1)
            throw Reading_Error("unexpected end of input while reading a datum" +
                                at_line(stream));

        if (character == '(') {
            stream.get();
            return read_list(stream);
        }
        if (character == ')')
            throw Unexpected_Token("unexpected ')'" + at_line(stream));
        if (character == '\'') {
            stream.get();
            return read_quoted(stream);
        }
        if (character == '"') {
            stream.get();
            return read_string(stream);
        }
        if (character == '#') {
            stream.get();
            return read_sharp(stream);
        }
        return read_atom(stream);
    }
}
