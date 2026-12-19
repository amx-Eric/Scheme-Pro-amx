#include "Evaluator.h"
#include "Analyzer.h"
#include "Exception.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace Datum_Utility;
    using SchemeException::Evaluator_Error;
    using SchemeException::Unexpected_Type;

    [[nodiscard]] Datum void_datum()
    {
        return Datum(new VoidDatum());
    }

    [[nodiscard]] Datum make_boolean(bool value)
    {
        return Datum(new BooleanDatum(value));
    }

    [[nodiscard]] Datum make_integer(int value)
    {
        return Datum(new IntegerDatum(value));
    }

    [[nodiscard]] Datum make_rational(int numerator, int denominator)
    {
        return Datum(new RationalNumberDatum({numerator, denominator}));
    }

    [[nodiscard]] Datum make_pair(Datum car, Datum cdr)
    {
        return Datum(new PairDatum({std::move(car), std::move(cdr)}));
    }

    [[nodiscard]] Datum nil_datum()
    {
        return Datum(NilAccessor::nil_datum());
    }

    struct Number {
        long long numerator;
        long long denominator;
    };

    [[nodiscard]] bool is_number(const Datum& datum)
    {
        return datum.getType() == Datum_Type::D_Integer ||
               datum.getType() == Datum_Type::D_Rational;
    }

    [[nodiscard]] Number to_number(const Datum& datum)
    {
        if (datum.getType() == Datum_Type::D_Integer) {
            const auto value = std::static_pointer_cast<IntegerDatum>(datum.base)->value;
            return {value, 1};
        }
        if (datum.getType() == Datum_Type::D_Rational) {
            const auto value =
                std::static_pointer_cast<RationalNumberDatum>(datum.base)->value;
            return {value.first, value.second};
        }
        throw Unexpected_Type("expected a number");
    }

    [[nodiscard]] Datum from_number(long long numerator, long long denominator)
    {
        if (denominator == 0)
            throw Evaluator_Error("division by zero");
        if (denominator < 0) {
            numerator = -numerator;
            denominator = -denominator;
        }
        const long long magnitude = numerator < 0 ? -numerator : numerator;
        const long long divisor = std::gcd(magnitude, denominator);
        numerator /= divisor;
        denominator /= divisor;

        constexpr long long kMin = std::numeric_limits<int>::min();
        constexpr long long kMax = std::numeric_limits<int>::max();
        if (numerator < kMin || numerator > kMax || denominator > kMax)
            throw Evaluator_Error("number out of range");
        if (denominator == 1)
            return make_integer(static_cast<int>(numerator));
        return make_rational(static_cast<int>(numerator), static_cast<int>(denominator));
    }

    [[nodiscard]] Datum add_numbers(const Datum& left, const Datum& right)
    {
        const Number a = to_number(left);
        const Number b = to_number(right);
        return from_number(a.numerator * b.denominator + b.numerator * a.denominator,
                           a.denominator * b.denominator);
    }

    [[nodiscard]] Datum subtract_numbers(const Datum& left, const Datum& right)
    {
        const Number a = to_number(left);
        const Number b = to_number(right);
        return from_number(a.numerator * b.denominator - b.numerator * a.denominator,
                           a.denominator * b.denominator);
    }

    [[nodiscard]] Datum multiply_numbers(const Datum& left, const Datum& right)
    {
        const Number a = to_number(left);
        const Number b = to_number(right);
        return from_number(a.numerator * b.numerator, a.denominator * b.denominator);
    }

    [[nodiscard]] Datum divide_numbers(const Datum& left, const Datum& right)
    {
        const Number a = to_number(left);
        const Number b = to_number(right);
        if (b.numerator == 0)
            throw Evaluator_Error("division by zero");
        return from_number(a.numerator * b.denominator, a.denominator * b.numerator);
    }

    [[nodiscard]] int compare_numbers(const Number& a, const Number& b)
    {
        const long long left = a.numerator * b.denominator;
        const long long right = b.numerator * a.denominator;
        if (left < right) return -1;
        if (left > right) return 1;
        return 0;
    }

    void check_arity(const std::vector<Datum>& arguments, std::size_t expected,
                     const std::string& name)
    {
        if (arguments.size() != expected)
            throw Evaluator_Error(name + " expects " + std::to_string(expected) +
                                  " argument(s), got " + std::to_string(arguments.size()));
    }

    [[nodiscard]] Datum primitive_add(const std::vector<Datum>& arguments)
    {
        Datum result = make_integer(0);
        for (const Datum& argument : arguments)
            result = add_numbers(result, argument);
        return result;
    }

    [[nodiscard]] Datum primitive_subtract(const std::vector<Datum>& arguments)
    {
        if (arguments.empty())
            throw Evaluator_Error("- expects at least one argument");
        const Number first = to_number(arguments.front());
        if (arguments.size() == 1)
            return from_number(-first.numerator, first.denominator);
        Datum result = from_number(first.numerator, first.denominator);
        for (std::size_t i = 1; i < arguments.size(); ++i)
            result = subtract_numbers(result, arguments[i]);
        return result;
    }

    [[nodiscard]] Datum primitive_multiply(const std::vector<Datum>& arguments)
    {
        Datum result = make_integer(1);
        for (const Datum& argument : arguments)
            result = multiply_numbers(result, argument);
        return result;
    }

    [[nodiscard]] Datum primitive_divide(const std::vector<Datum>& arguments)
    {
        if (arguments.empty())
            throw Evaluator_Error("/ expects at least one argument");
        const Number first = to_number(arguments.front());
        if (arguments.size() == 1) {
            if (first.numerator == 0)
                throw Evaluator_Error("division by zero");
            return from_number(first.denominator, first.numerator);
        }
        Datum result = from_number(first.numerator, first.denominator);
        for (std::size_t i = 1; i < arguments.size(); ++i)
            result = divide_numbers(result, arguments[i]);
        return result;
    }

    [[nodiscard]] Datum compare_chain(const std::vector<Datum>& arguments, int kind)
    {
        if (arguments.size() < 2)
            throw Evaluator_Error("comparison expects at least two arguments");
        for (const Datum& argument : arguments)
            (void)to_number(argument);
        for (std::size_t i = 1; i < arguments.size(); ++i) {
            const int order = compare_numbers(to_number(arguments[i - 1]),
                                              to_number(arguments[i]));
            bool satisfied = false;
            switch (kind) {
                case 0: satisfied = order == 0; break;
                case 1: satisfied = order < 0; break;
                case 2: satisfied = order > 0; break;
                case 3: satisfied = order <= 0; break;
                default: satisfied = order >= 0; break;
            }
            if (!satisfied)
                return make_boolean(false);
        }
        return make_boolean(true);
    }

    [[nodiscard]] Datum primitive_cons(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 2, "cons");
        return make_pair(arguments[0], arguments[1]);
    }

    [[nodiscard]] Datum primitive_car(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "car");
        if (arguments[0].getType() != Datum_Type::D_Pair)
            throw Unexpected_Type("car requires a pair");
        return std::static_pointer_cast<PairDatum>(arguments[0].base)->value.first;
    }

    [[nodiscard]] Datum primitive_cdr(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "cdr");
        if (arguments[0].getType() != Datum_Type::D_Pair)
            throw Unexpected_Type("cdr requires a pair");
        return std::static_pointer_cast<PairDatum>(arguments[0].base)->value.second;
    }

    [[nodiscard]] Datum primitive_list(const std::vector<Datum>& arguments)
    {
        Datum result = nil_datum();
        for (auto it = arguments.rbegin(); it != arguments.rend(); ++it)
            result = make_pair(*it, result);
        return result;
    }

    [[nodiscard]] Datum primitive_is_pair(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "pair?");
        return make_boolean(arguments[0].getType() == Datum_Type::D_Pair);
    }

    [[nodiscard]] Datum primitive_is_null(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "null?");
        return make_boolean(arguments[0].getType() == Datum_Type::D_NIL);
    }

    [[nodiscard]] Datum primitive_is_list(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "list?");
        Datum current = arguments[0];
        while (current.getType() == Datum_Type::D_Pair)
            current = std::static_pointer_cast<PairDatum>(current.base)->value.second;
        return make_boolean(current.getType() == Datum_Type::D_NIL);
    }

    [[nodiscard]] Datum primitive_not(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "not");
        const Datum& value = arguments[0];
        const bool is_false = value.getType() == Datum_Type::D_Boolean &&
            !std::static_pointer_cast<BooleanDatum>(value.base)->value;
        return make_boolean(is_false);
    }

    [[nodiscard]] Datum primitive_is_boolean(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "boolean?");
        return make_boolean(arguments[0].getType() == Datum_Type::D_Boolean);
    }

    [[nodiscard]] Datum primitive_is_number(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "number?");
        return make_boolean(is_number(arguments[0]));
    }

    [[nodiscard]] Datum primitive_is_symbol(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "symbol?");
        return make_boolean(arguments[0].getType() == Datum_Type::D_Symbol);
    }

    [[nodiscard]] bool eq_datum(const Datum& left, const Datum& right)
    {
        if (left.getType() == Datum_Type::D_Integer &&
            right.getType() == Datum_Type::D_Integer)
            return std::static_pointer_cast<IntegerDatum>(left.base)->value ==
                   std::static_pointer_cast<IntegerDatum>(right.base)->value;
        if (left.getType() == Datum_Type::D_Boolean &&
            right.getType() == Datum_Type::D_Boolean)
            return std::static_pointer_cast<BooleanDatum>(left.base)->value ==
                   std::static_pointer_cast<BooleanDatum>(right.base)->value;
        if (left.getType() == Datum_Type::D_Symbol &&
            right.getType() == Datum_Type::D_Symbol)
            return std::static_pointer_cast<SymbolDatum>(left.base)->value ==
                   std::static_pointer_cast<SymbolDatum>(right.base)->value;
        return left.base == right.base;
    }

    [[nodiscard]] bool equal_datum(const Datum& left, const Datum& right)
    {
        const Datum_Type a = left.getType();
        const Datum_Type b = right.getType();
        if (is_number(left) && is_number(right))
            return compare_numbers(to_number(left), to_number(right)) == 0;
        if (a != b)
            return false;
        switch (a) {
            case Datum_Type::D_Boolean:
                return std::static_pointer_cast<BooleanDatum>(left.base)->value ==
                       std::static_pointer_cast<BooleanDatum>(right.base)->value;
            case Datum_Type::D_Character:
                return std::static_pointer_cast<CharacterDatum>(left.base)->value ==
                       std::static_pointer_cast<CharacterDatum>(right.base)->value;
            case Datum_Type::D_String:
                return std::static_pointer_cast<StringDatum>(left.base)->value ==
                       std::static_pointer_cast<StringDatum>(right.base)->value;
            case Datum_Type::D_Symbol:
                return std::static_pointer_cast<SymbolDatum>(left.base)->value ==
                       std::static_pointer_cast<SymbolDatum>(right.base)->value;
            case Datum_Type::D_Pair: {
                const auto first = std::static_pointer_cast<PairDatum>(left.base);
                const auto second = std::static_pointer_cast<PairDatum>(right.base);
                return equal_datum(first->value.first, second->value.first) &&
                       equal_datum(first->value.second, second->value.second);
            }
            case Datum_Type::D_NIL:
                return true;
            default:
                return left.base == right.base;
        }
    }

    [[nodiscard]] Datum primitive_eq(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 2, "eq?");
        return make_boolean(eq_datum(arguments[0], arguments[1]));
    }

    [[nodiscard]] Datum primitive_equal(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 2, "equal?");
        return make_boolean(equal_datum(arguments[0], arguments[1]));
    }

    [[nodiscard]] Datum primitive_write(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 1, "write");
        arguments[0].base->write(std::cout);
        return void_datum();
    }

    [[nodiscard]] Datum primitive_newline(const std::vector<Datum>& arguments)
    {
        check_arity(arguments, 0, "newline");
        std::cout << '\n';
        return void_datum();
    }
}

namespace Evaluator {
    EvalResult::EvalResult(Datum value) : result(std::move(value)) {}
    EvalResult::EvalResult(TailCall call) : result(std::move(call)) {}
    EvalResult EvalResult::tail_call(Datum procedure, std::vector<Datum> arguments,
                                     std::shared_ptr<Env> environment)
    {
        return TailCall{std::move(procedure), std::move(arguments), std::move(environment)};
    }

    ProcedureDatum::ProcedureDatum(Datum_Type type) : DatumBase(type) {}
    void ProcedureDatum::write(std::ostream& output) const { output << "#<procedure>"; }

    PrimitiveProcedure::PrimitiveProcedure(
        std::string name, std::function<Datum(const std::vector<Datum>&)> function)
        : ProcedureDatum(Datum_Type::D_Primitive), name(std::move(name)),
          function(std::move(function)) {}

    EvalResult PrimitiveProcedure::apply(const std::vector<Datum>& arguments, Env&) const
    {
        return EvalResult(function(arguments));
    }

    ClosureProcedure::ClosureProcedure(std::vector<std::string> parameters,
                                       std::optional<std::string> rest_parameter,
                                       std::vector<ASTNode> body,
                                       std::shared_ptr<Env> captured_environment)
        : ProcedureDatum(Datum_Type::D_Closure), parameters(std::move(parameters)),
          rest_parameter(std::move(rest_parameter)), body(std::move(body)),
          captured_environment(std::move(captured_environment)) {}

    EvalResult ClosureProcedure::apply(const std::vector<Datum>& arguments, Env&) const
    {
        if (rest_parameter) {
            if (arguments.size() < parameters.size())
                throw SchemeException::Evaluator_Error("too few arguments");
        } else if (arguments.size() != parameters.size()) {
            throw SchemeException::Evaluator_Error("wrong number of arguments");
        }

        auto frame = std::make_shared<Env>(captured_environment);
        for (std::size_t i = 0; i < parameters.size(); ++i)
            frame->add(arguments[i]);
        if (rest_parameter) {
            Datum rest = nil_datum();
            for (std::size_t i = arguments.size(); i > parameters.size(); --i)
                rest = make_pair(arguments[i - 1], rest);
            frame->add(std::move(rest));
        }

        for (std::size_t i = 0; i + 1 < body.size(); ++i)
            (void)evaluate(*body[i].get(), *frame, false);
        return body.back()->eval(*frame, true);
    }

    Datum evaluate(const ASTNodeBase& node, Env& env, bool tail_position)
    {
        EvalResult result = node.eval(env, tail_position);
        if (const auto* call = std::get_if<TailCall>(&result.result))
            return apply(call->procedure, call->arguments, *call->environment);
        return std::get<Datum>(result.result);
    }

    Datum apply(const Datum& procedure, const std::vector<Datum>& arguments, Env& env)
    {
        Datum current = procedure;
        std::vector<Datum> args = arguments;
        Env* current_env = &env;
        std::shared_ptr<Env> holder;
        for (;;) {
            if (current.getType() != Datum_Type::D_Primitive &&
                current.getType() != Datum_Type::D_Closure)
                throw SchemeException::Unexpected_Type("attempt to call a non-procedure");
            const auto* callable =
                static_cast<const ProcedureDatum*>(current.base.get());
            EvalResult result = callable->apply(args, *current_env);
            if (const auto* call = std::get_if<TailCall>(&result.result)) {
                current = call->procedure;
                args = call->arguments;
                holder = call->environment;
                current_env = holder.get();
                continue;
            }
            return std::get<Datum>(result.result);
        }
    }

    std::shared_ptr<Env> make_global_environment(CompileEnv& compile_env)
    {
        auto global = std::make_shared<Env>();
        const auto install = [&](const char* name,
                                 std::function<Datum(const std::vector<Datum>&)> function) {
            global->add(Datum(new PrimitiveProcedure(name, std::move(function))));
            compile_env.add(name);
        };

        install("+", primitive_add);
        install("-", primitive_subtract);
        install("*", primitive_multiply);
        install("/", primitive_divide);
        install("=", [](const std::vector<Datum>& args) { return compare_chain(args, 0); });
        install("<", [](const std::vector<Datum>& args) { return compare_chain(args, 1); });
        install(">", [](const std::vector<Datum>& args) { return compare_chain(args, 2); });
        install("<=", [](const std::vector<Datum>& args) { return compare_chain(args, 3); });
        install(">=", [](const std::vector<Datum>& args) { return compare_chain(args, 4); });
        install("cons", primitive_cons);
        install("car", primitive_car);
        install("cdr", primitive_cdr);
        install("list", primitive_list);
        install("null?", primitive_is_null);
        install("pair?", primitive_is_pair);
        install("list?", primitive_is_list);
        install("not", primitive_not);
        install("boolean?", primitive_is_boolean);
        install("number?", primitive_is_number);
        install("symbol?", primitive_is_symbol);
        install("eq?", primitive_eq);
        install("equal?", primitive_equal);
        install("write", primitive_write);
        install("newline", primitive_newline);
        return global;
    }
}
