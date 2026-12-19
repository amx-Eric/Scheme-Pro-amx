#include "Analyzer.h"
#include "Exception.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// ===========================================================================
// AST nodes
//
// The Analyzer turns a Datum (which is still "syntax") into an AST (which is
// "executable form").  Every node knows how to evaluate itself; the actual
// runtime (Env lookup, procedure application, primitives) lives in
// Evaluator.cpp and is filled in by the Evaluation subtask.
//
// Variable references store a *lexical address* (depth, index) resolved at
// analysis time, instead of a name string.  Closure calls build one runtime
// frame per call, so the runtime layout mirrors CompileEnv exactly.
// ===========================================================================
namespace {
    using namespace Datum_Utility;
    using SchemeException::Analyzer_Error;
    using SchemeException::Double_Definition;

    [[nodiscard]] Datum void_datum()
    {
        return Datum(new VoidDatum());
    }

    [[nodiscard]] std::string symbol_name(const Datum& datum)
    {
        return std::static_pointer_cast<SymbolDatum>(datum.base)->value;
    }

    // Only #f is false in Scheme; every other value (including 0 and '()) is true.
    [[nodiscard]] bool is_truthy(const Datum& value)
    {
        if (value.getType() == Datum_Type::D_Boolean)
            return std::static_pointer_cast<BooleanDatum>(value.base)->value;
        return true;
    }

    // -----------------------------------------------------------------------
    // Node definitions
    // -----------------------------------------------------------------------

    // Self-evaluating literals: booleans, numbers, characters, strings.
    class LiteralNode final : public AST::ASTNodeBase {
    public:
        explicit LiteralNode(Datum value) : value_(std::move(value)) {}
        Evaluator::EvalResult eval(Frame::Env&, bool) const override
        {
            return Evaluator::EvalResult(value_);
        }
    private:
        Datum value_;
    };

    // (quote datum): the datum is returned as-is, never analyzed.
    class QuoteNode final : public AST::ASTNodeBase {
    public:
        explicit QuoteNode(Datum value) : value_(std::move(value)) {}
        Evaluator::EvalResult eval(Frame::Env&, bool) const override
        {
            return Evaluator::EvalResult(value_);
        }
    private:
        Datum value_;
    };

    // A variable reference already resolved to (depth, index).
    class VariableNode final : public AST::ASTNodeBase {
    public:
        VariableNode(int depth, int index) : depth_(depth), index_(index) {}
        Evaluator::EvalResult eval(Frame::Env& env, bool) const override
        {
            return Evaluator::EvalResult(env.get(depth_, index_));
        }
    private:
        int depth_;
        int index_;
    };

    class IfNode final : public AST::ASTNodeBase {
    public:
        IfNode(AST::ASTNode test, AST::ASTNode consequent,
               std::optional<AST::ASTNode> alternative)
            : test_(std::move(test)), consequent_(std::move(consequent)),
              alternative_(std::move(alternative)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool tail_position) const override
        {
            if (is_truthy(Evaluator::evaluate(*test_.get(), env, false)))
                return consequent_->eval(env, tail_position);
            if (alternative_)
                return (*alternative_)->eval(env, tail_position);
            return Evaluator::EvalResult(void_datum());   // (if #f 1) -> Void
        }
    private:
        AST::ASTNode test_;
        AST::ASTNode consequent_;
        std::optional<AST::ASTNode> alternative_;
    };

    class BeginNode final : public AST::ASTNodeBase {
    public:
        explicit BeginNode(std::vector<AST::ASTNode> expressions)
            : expressions_(std::move(expressions)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool tail_position) const override
        {
            for (std::size_t i = 0; i + 1 < expressions_.size(); ++i)
                (void)Evaluator::evaluate(*expressions_[i].get(), env, false);
            return expressions_.back()->eval(env, tail_position);
        }
    private:
        std::vector<AST::ASTNode> expressions_;
    };

    // Top-level (define name init).  The name's slot was reserved in CompileEnv
    // before the initializer was analyzed, so the runtime appends a placeholder
    // first and then fills it in.  This keeps the runtime slot layout in step
    // with CompileEnv even if the initializer itself contains nested defines.
    class DefineNode final : public AST::ASTNodeBase {
    public:
        DefineNode(int depth, int index, AST::ASTNode init)
            : depth_(depth), index_(index), init_(std::move(init)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool) const override
        {
            env.add(void_datum());
            Datum value = Evaluator::evaluate(*init_.get(), env, false);
            env.set(depth_, index_, std::move(value));
            return Evaluator::EvalResult(void_datum());
        }
    private:
        int depth_;
        int index_;
        AST::ASTNode init_;
    };

    class SetNode final : public AST::ASTNodeBase {
    public:
        SetNode(int depth, int index, AST::ASTNode value)
            : depth_(depth), index_(index), value_(std::move(value)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool) const override
        {
            Datum value = Evaluator::evaluate(*value_.get(), env, false);
            env.set(depth_, index_, std::move(value));
            return Evaluator::EvalResult(void_datum());
        }
    private:
        int depth_;
        int index_;
        AST::ASTNode value_;
    };

    // (lambda formals body ...): evaluating it only builds a closure that
    // remembers the current lexical environment; the body runs on call.
    class LambdaNode final : public AST::ASTNodeBase {
    public:
        LambdaNode(std::vector<std::string> parameters,
                   std::optional<std::string> rest_parameter,
                   std::vector<AST::ASTNode> body)
            : parameters_(std::move(parameters)),
              rest_parameter_(std::move(rest_parameter)),
              body_(std::move(body)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool) const override
        {
            auto closure = std::make_shared<Evaluator::ClosureProcedure>(
                parameters_, rest_parameter_, body_, env.shared_from_this());
            return Evaluator::EvalResult(Datum(closure));
        }
    private:
        std::vector<std::string> parameters_;
        std::optional<std::string> rest_parameter_;
        std::vector<AST::ASTNode> body_;
    };

    // (operator operand ...): evaluate operator and operands left to right.
    // In tail position it returns a TailCall instead of recursing, which is
    // what makes proper tail recursion possible in Evaluator::apply.
    class CallNode final : public AST::ASTNodeBase {
    public:
        CallNode(AST::ASTNode procedure, std::vector<AST::ASTNode> arguments)
            : procedure_(std::move(procedure)), arguments_(std::move(arguments)) {}

        Evaluator::EvalResult eval(Frame::Env& env, bool tail_position) const override
        {
            Datum procedure = Evaluator::evaluate(*procedure_.get(), env, false);
            std::vector<Datum> arguments;
            arguments.reserve(arguments_.size());
            for (const auto& argument : arguments_)
                arguments.push_back(Evaluator::evaluate(*argument.get(), env, false));
            if (tail_position)
                return Evaluator::EvalResult::tail_call(
                    std::move(procedure), std::move(arguments), env.shared_from_this());
            return Evaluator::EvalResult(Evaluator::apply(procedure, arguments, env));
        }
    private:
        AST::ASTNode procedure_;
        std::vector<AST::ASTNode> arguments_;
    };

    // -----------------------------------------------------------------------
    // Analysis helpers
    // -----------------------------------------------------------------------

    AST::ASTNode analyze_expr(const Datum& datum, Frame::CompileEnv& env);

    // Walk a pair chain and collect its elements.  Returns false for improper
    // lists such as (a . b) -- those are valid data but not a valid call form.
    [[nodiscard]] bool collect_elements(const Datum& datum, std::vector<Datum>& elements)
    {
        Datum current = datum;
        while (current.getType() == Datum_Type::D_Pair) {
            const auto pair = std::static_pointer_cast<PairDatum>(current.base);
            elements.push_back(pair->value.first);
            current = pair->value.second;
        }
        return current.getType() == Datum_Type::D_NIL;
    }

    [[nodiscard]] Frame::CompileEnv* root_of(Frame::CompileEnv& env)
    {
        Frame::CompileEnv* root = &env;
        while (root->parent) root = root->parent;
        return root;
    }

    // Analyze formals and body of a lambda (shared by (lambda ...) and the
    // (define (f ...) body ...) shorthand).
    AST::ASTNode analyze_lambda(const Datum& formals, const std::vector<Datum>& body,
                                Frame::CompileEnv& env)
    {
        std::vector<std::string> parameters;
        std::optional<std::string> rest_parameter;
        std::unordered_set<std::string> seen;

        const auto register_parameter = [&](const Datum& datum) -> std::string {
            if (datum.getType() != Datum_Type::D_Symbol)
                throw Analyzer_Error("lambda parameter must be a symbol");
            std::string name = symbol_name(datum);
            if (!seen.insert(name).second)
                throw Analyzer_Error("duplicate lambda parameter '" + name + "'");
            return name;
        };

        // formals is one of:  ()  |  sym  |  (x y)  |  (x y . rest)  |  (x . rest)
        Datum current = formals;
        if (current.getType() == Datum_Type::D_Symbol) {
            rest_parameter = register_parameter(current);
        } else {
            while (current.getType() == Datum_Type::D_Pair) {
                const auto pair = std::static_pointer_cast<PairDatum>(current.base);
                parameters.push_back(register_parameter(pair->value.first));
                current = pair->value.second;
            }
            if (current.getType() == Datum_Type::D_Symbol)
                rest_parameter = register_parameter(current);
            else if (current.getType() != Datum_Type::D_NIL)
                throw Analyzer_Error("invalid lambda parameter list");
        }

        if (body.empty())
            throw Analyzer_Error("lambda requires at least one body expression");

        std::vector<std::string> locals = parameters;
        if (rest_parameter) locals.push_back(*rest_parameter);

        // The body sees a new compile-time frame: parameters shadow outer names.
        Frame::CompileEnv child(&env, locals);
        std::vector<AST::ASTNode> body_nodes;
        body_nodes.reserve(body.size());
        for (const Datum& datum : body)
            body_nodes.push_back(analyze_expr(datum, child));

        return AST::ASTNode(std::make_shared<LambdaNode>(
            std::move(parameters), std::move(rest_parameter), std::move(body_nodes)));
    }

    AST::ASTNode analyze_expr(const Datum& datum, Frame::CompileEnv& env)
    {
        // ---- self-evaluating atoms ----------------------------------------
        switch (datum.getType()) {
            case Datum_Type::D_Boolean:
            case Datum_Type::D_Integer:
            case Datum_Type::D_Rational:
            case Datum_Type::D_Character:
            case Datum_Type::D_String:
                return AST::ASTNode(std::make_shared<LiteralNode>(datum));
            case Datum_Type::D_Symbol: {
                const std::string name = symbol_name(datum);
                const auto [depth, index] = env.resolve(name);
                if (depth < 0)
                    throw Analyzer_Error("unbound variable '" + name + "'");
                return AST::ASTNode(std::make_shared<VariableNode>(depth, index));
            }
            case Datum_Type::D_Pair:
                break;
            default:
                // (), procedures, Void ... are not expression syntax.
                throw Analyzer_Error("datum is not a valid expression");
        }

        // ---- a pair: special form or procedure call -----------------------
        std::vector<Datum> elements;
        if (!collect_elements(datum, elements))
            throw Analyzer_Error("improper list in expression position");

        // The head is only treated as a keyword when it is a symbol.  A
        // computed operator like ((if #t + -) 1 2) is an ordinary call.
        if (elements.front().getType() == Datum_Type::D_Symbol) {
            const std::string keyword = symbol_name(elements.front());

            if (keyword == "quote") {
                if (elements.size() != 2)
                    throw Analyzer_Error("quote expects exactly one datum");
                return AST::ASTNode(std::make_shared<QuoteNode>(elements[1]));
            }

            if (keyword == "if") {
                if (elements.size() != 3 && elements.size() != 4)
                    throw Analyzer_Error("if expects a test, a consequent and an optional alternative");
                AST::ASTNode test = analyze_expr(elements[1], env);
                AST::ASTNode consequent = analyze_expr(elements[2], env);
                std::optional<AST::ASTNode> alternative;
                if (elements.size() == 4)
                    alternative.emplace(analyze_expr(elements[3], env));
                return AST::ASTNode(std::make_shared<IfNode>(
                    std::move(test), std::move(consequent), std::move(alternative)));
            }

            if (keyword == "begin") {
                if (elements.size() < 2)
                    throw Analyzer_Error("begin requires at least one expression");
                std::vector<AST::ASTNode> expressions;
                expressions.reserve(elements.size() - 1);
                for (std::size_t i = 1; i < elements.size(); ++i)
                    expressions.push_back(analyze_expr(elements[i], env));
                return AST::ASTNode(std::make_shared<BeginNode>(std::move(expressions)));
            }

            if (keyword == "define") {
                if (!env.is_global())
                    throw Analyzer_Error("define is only allowed at top level");
                if (elements.size() < 3)
                    throw Analyzer_Error("invalid define form");

                std::string name;
                bool function_form = false;
                Datum formals(NilAccessor::nil_datum());
                std::vector<Datum> body;
                const Datum* init_datum = nullptr;

                if (elements[1].getType() == Datum_Type::D_Symbol) {
                    // (define name expression)
                    if (elements.size() != 3)
                        throw Analyzer_Error("define expects (define name expression)");
                    name = symbol_name(elements[1]);
                    init_datum = &elements[2];
                } else if (elements[1].getType() == Datum_Type::D_Pair) {
                    // (define (name param ...) body ...)  [also (name . rest)]
                    const auto target = std::static_pointer_cast<PairDatum>(elements[1].base);
                    if (target->value.first.getType() != Datum_Type::D_Symbol)
                        throw Analyzer_Error("define name must be a symbol");
                    name = symbol_name(target->value.first);
                    formals = target->value.second;
                    body.assign(elements.begin() + 2, elements.end());
                    if (body.empty())
                        throw Analyzer_Error("procedure define requires at least one body expression");
                    function_form = true;
                } else {
                    throw Analyzer_Error("invalid define target");
                }

                // Duplicate top-level names are rejected; remember the slot
                // count so a failed initializer leaves CompileEnv untouched.
                Frame::CompileEnv* root = root_of(env);
                if (std::find(root->local_vars.begin(), root->local_vars.end(), name) !=
                    root->local_vars.end())
                    throw Double_Definition("duplicate top-level definition of '" + name + "'");

                const std::size_t previous_size = root->local_vars.size();
                const auto [depth, index] = env.add(name);   // reserve before analyzing init

                std::optional<AST::ASTNode> init_node;
                try {
                    if (function_form)
                        init_node.emplace(analyze_lambda(formals, body, env));
                    else
                        init_node.emplace(analyze_expr(*init_datum, env));
                } catch (...) {
                    // Roll back the reservation (and anything a nested top-level
                    // define inside the initializer may have added).
                    while (root->local_vars.size() > previous_size)
                        root->remove_last();
                    throw;
                }

                return AST::ASTNode(std::make_shared<DefineNode>(
                    depth, index, std::move(*init_node)));
            }

            if (keyword == "set!") {
                if (elements.size() != 3)
                    throw Analyzer_Error("set! expects a variable and a value");
                if (elements[1].getType() != Datum_Type::D_Symbol)
                    throw Analyzer_Error("set! target must be a symbol");
                const std::string name = symbol_name(elements[1]);
                const auto [depth, index] = env.resolve(name);
                if (depth < 0)
                    throw Analyzer_Error("set! of unbound variable '" + name + "'");
                AST::ASTNode value = analyze_expr(elements[2], env);
                return AST::ASTNode(std::make_shared<SetNode>(depth, index, std::move(value)));
            }

            if (keyword == "lambda") {
                if (elements.size() < 3)
                    throw Analyzer_Error("lambda expects formals and at least one body expression");
                std::vector<Datum> body(elements.begin() + 2, elements.end());
                return analyze_lambda(elements[1], body, env);
            }
            // Any other head symbol is an ordinary variable reference
            // (let/cond/and/or/... are handled by the Expander; if the
            // Expander has not run, mentioning them here fails as unbound).
        }

        // ---- ordinary procedure call: (operator operand ...) --------------
        AST::ASTNode procedure = analyze_expr(elements[0], env);
        std::vector<AST::ASTNode> arguments;
        arguments.reserve(elements.size() - 1);
        for (std::size_t i = 1; i < elements.size(); ++i)
            arguments.push_back(analyze_expr(elements[i], env));
        return AST::ASTNode(std::make_shared<CallNode>(
            std::move(procedure), std::move(arguments)));
    }
}

namespace AST {
    ASTNode::ASTNode(ASTNodeBase* value) : root(value) {}
    ASTNode::ASTNode(std::shared_ptr<ASTNodeBase> value) : root(std::move(value)) {}
    ASTNodeBase* ASTNode::operator->() const { return root.get(); }
    ASTNodeBase& ASTNode::operator*() const { return *root; }
    ASTNodeBase* ASTNode::get() const { return root.get(); }
}

namespace Analyzer {
    AST::ASTNode analyze(const Datum_Utility::Datum& datum, Frame::CompileEnv& env)
    {
        return analyze_expr(datum, env);
    }
}
