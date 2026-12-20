#include "Expander.h"
#include "Exception.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
    using namespace Datum_Utility;
    using SchemeException::Expander_Error;

    [[nodiscard]] Datum make_nil()
    {
        return Datum(NilAccessor::nil_datum());
    }

    [[nodiscard]] Datum make_boolean(bool value)
    {
        return Datum(new BooleanDatum(value));
    }

    [[nodiscard]] Datum make_symbol(const std::string& value)
    {
        return Datum(new SymbolDatum(value));
    }

    [[nodiscard]] Datum make_pair(Datum car, Datum cdr)
    {
        return Datum(new PairDatum({std::move(car), std::move(cdr)}));
    }

    [[nodiscard]] Datum make_list(const std::vector<Datum>& elements)
    {
        Datum result = make_nil();
        for (auto it = elements.rbegin(); it != elements.rend(); ++it)
            result = make_pair(*it, result);
        return result;
    }

    [[nodiscard]] bool is_symbol(const Datum& datum)
    {
        return datum.getType() == Datum_Type::D_Symbol;
    }

    [[nodiscard]] std::string symbol_name(const Datum& datum)
    {
        return std::static_pointer_cast<SymbolDatum>(datum.base)->value;
    }

    [[nodiscard]] bool is_named_symbol(const Datum& datum, const std::string& name)
    {
        return is_symbol(datum) && symbol_name(datum) == name;
    }

    [[nodiscard]] bool is_number(const Datum& datum)
    {
        return datum.getType() == Datum_Type::D_Integer ||
               datum.getType() == Datum_Type::D_Rational;
    }

    [[nodiscard]] std::pair<long long, long long> number_value(const Datum& datum)
    {
        if (datum.getType() == Datum_Type::D_Integer) {
            const auto value = std::static_pointer_cast<IntegerDatum>(datum.base)->value;
            return {value, 1};
        }
        const auto value = std::static_pointer_cast<RationalNumberDatum>(datum.base)->value;
        return {value.first, value.second};
    }

    [[nodiscard]] bool datum_equal(const Datum& left, const Datum& right)
    {
        if (is_number(left) && is_number(right)) {
            const auto a = number_value(left);
            const auto b = number_value(right);
            return a.first * b.second == b.first * a.second;
        }
        if (left.getType() != right.getType())
            return false;
        switch (left.getType()) {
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
                return symbol_name(left) == symbol_name(right);
            case Datum_Type::D_Pair: {
                const auto a = std::static_pointer_cast<PairDatum>(left.base);
                const auto b = std::static_pointer_cast<PairDatum>(right.base);
                return datum_equal(a->value.first, b->value.first) &&
                       datum_equal(a->value.second, b->value.second);
            }
            case Datum_Type::D_NIL:
                return true;
            default:
                return left.base == right.base;
        }
    }

    [[nodiscard]] bool proper_list_elements(const Datum& datum, std::vector<Datum>& elements)
    {
        Datum current = datum;
        while (current.getType() == Datum_Type::D_Pair) {
            const auto pair = std::static_pointer_cast<PairDatum>(current.base);
            elements.push_back(pair->value.first);
            current = pair->value.second;
        }
        return current.getType() == Datum_Type::D_NIL;
    }

    struct ListItem {
        Datum item;
        bool ellipsis = false;
    };

    void split_list_items(const Datum& list, std::vector<ListItem>& items, Datum& tail)
    {
        Datum current = list;
        while (current.getType() == Datum_Type::D_Pair) {
            const auto pair = std::static_pointer_cast<PairDatum>(current.base);
            Datum item = pair->value.first;
            Datum rest = pair->value.second;
            bool repeated = false;
            if (rest.getType() == Datum_Type::D_Pair) {
                const auto next = std::static_pointer_cast<PairDatum>(rest.base);
                if (is_named_symbol(next->value.first, "...")) {
                    repeated = true;
                    rest = next->value.second;
                }
            }
            items.push_back({std::move(item), repeated});
            current = rest;
        }
        tail = current;
    }

    struct Binding {
        bool is_repeated = false;
        Datum value;
        std::vector<Binding> elements;

        explicit Binding(Datum single)
            : value(std::move(single)) {}
        explicit Binding(std::vector<Binding> sequence)
            : is_repeated(true), value(NilAccessor::nil_datum()),
              elements(std::move(sequence)) {}
    };

    using Bindings = std::map<std::string, Binding>;

    void collect_pattern_variables(const Datum& pattern,
                                   const std::unordered_set<std::string>& literals,
                                   std::unordered_set<std::string>& names)
    {
        if (is_symbol(pattern)) {
            const std::string name = symbol_name(pattern);
            if (name != "_" && name != "..." && !literals.count(name))
                names.insert(name);
            return;
        }
        if (pattern.getType() != Datum_Type::D_Pair)
            return;
        Datum current = pattern;
        while (current.getType() == Datum_Type::D_Pair) {
            const auto pair = std::static_pointer_cast<PairDatum>(current.base);
            collect_pattern_variables(pair->value.first, literals, names);
            current = pair->value.second;
        }
        if (current.getType() != Datum_Type::D_NIL)
            collect_pattern_variables(current, literals, names);
    }

    std::optional<Bindings> match_pattern(const Datum& pattern, const Datum& input,
                                          const std::unordered_set<std::string>& literals,
                                          Bindings environment);

    std::optional<Bindings> match_items(const std::vector<ListItem>& items,
                                        std::size_t position, const Datum& tail,
                                        const Datum& input,
                                        const std::unordered_set<std::string>& literals,
                                        Bindings environment)
    {
        if (position == items.size())
            return match_pattern(tail, input, literals, std::move(environment));

        const ListItem& item = items[position];
        if (!item.ellipsis) {
            if (input.getType() != Datum_Type::D_Pair)
                return std::nullopt;
            const auto pair = std::static_pointer_cast<PairDatum>(input.base);
            auto matched = match_pattern(item.item, pair->value.first, literals,
                                         std::move(environment));
            if (!matched)
                return std::nullopt;
            return match_items(items, position + 1, tail, pair->value.second, literals,
                               std::move(*matched));
        }

        std::unordered_set<std::string> names;
        collect_pattern_variables(item.item, literals, names);

        std::vector<Datum> elements;
        Datum cursor = input;
        while (cursor.getType() == Datum_Type::D_Pair) {
            const auto pair = std::static_pointer_cast<PairDatum>(cursor.base);
            elements.push_back(pair->value.first);
            cursor = pair->value.second;
        }

        for (std::size_t count = 0; count <= elements.size(); ++count) {
            std::map<std::string, std::vector<Binding>> collected;
            bool ok = true;
            for (std::size_t i = 0; i < count; ++i) {
                Bindings local;
                auto matched = match_pattern(item.item, elements[i], literals, std::move(local));
                if (!matched) {
                    ok = false;
                    break;
                }
                for (const auto& [name, binding] : *matched) {
                    if (names.count(name))
                        collected[name].push_back(binding);
                }
            }
            if (!ok)
                continue;

            Bindings next = environment;
            for (const std::string& name : names)
                next.insert_or_assign(name, Binding(std::move(collected[name])));

            Datum remaining = input;
            for (std::size_t i = 0; i < count; ++i)
                remaining = std::static_pointer_cast<PairDatum>(remaining.base)->value.second;

            auto matched = match_items(items, position + 1, tail, remaining, literals,
                                       std::move(next));
            if (matched)
                return matched;
        }
        return std::nullopt;
    }

    std::optional<Bindings> match_pattern(const Datum& pattern, const Datum& input,
                                          const std::unordered_set<std::string>& literals,
                                          Bindings environment)
    {
        const Datum_Type type = pattern.getType();
        if (type == Datum_Type::D_Symbol) {
            const std::string name = symbol_name(pattern);
            if (name == "_")
                return environment;
            if (literals.count(name)) {
                if (is_named_symbol(input, name))
                    return environment;
                return std::nullopt;
            }
            if (name == "...")
                return std::nullopt;
            const auto found = environment.find(name);
            if (found != environment.end()) {
                if (found->second.is_repeated)
                    return std::nullopt;
                if (datum_equal(found->second.value, input))
                    return environment;
                return std::nullopt;
            }
            environment.emplace(name, Binding(input));
            return environment;
        }
        if (type == Datum_Type::D_Pair) {
            std::vector<ListItem> items;
            Datum tail = make_nil();
            split_list_items(pattern, items, tail);
            return match_items(items, 0, tail, input, literals, std::move(environment));
        }
        if (type == Datum_Type::D_NIL) {
            if (input.getType() == Datum_Type::D_NIL)
                return environment;
            return std::nullopt;
        }
        if (datum_equal(pattern, input))
            return environment;
        return std::nullopt;
    }

    struct Rule {
        Datum pattern_tail;
        Datum template_datum;
    };

    struct Macro {
        std::unordered_set<std::string> literals;
        std::vector<Rule> rules;
    };

    class Engine {
    public:
        std::unordered_map<std::string, Macro> macros;
        std::unordered_map<std::string, std::string> aliases;
        long long counter = 0;
        bool definition_section_closed = false;

        std::optional<Datum> expand_top_level(const Datum& datum)
        {
            if (datum.getType() == Datum_Type::D_Pair) {
                const auto pair = std::static_pointer_cast<PairDatum>(datum.base);
                if (is_named_symbol(pair->value.first, "define-syntax")) {
                    if (definition_section_closed)
                        throw Expander_Error(
                            "define-syntax is only allowed before the first expression");
                    register_macro(datum);
                    return std::nullopt;
                }
            }
            definition_section_closed = true;
            return expand_expr(datum);
        }

        void register_aliases(Frame::CompileEnv& environment) const
        {
            for (const auto& [introduced, original] : aliases)
                environment.add_alias(introduced, original);
        }

    private:
        [[nodiscard]] std::string fresh_name(const std::string& base)
        {
            ++counter;
            return base + "#" + std::to_string(counter);
        }

        [[nodiscard]] bool is_syntactic_name(const std::string& name) const
        {
            static const std::unordered_set<std::string> keywords = {
                "quote", "if", "begin", "define", "set!", "lambda",
                "let", "letrec", "cond", "and", "or",
                "define-syntax", "syntax-rules", "else", "=>", "_", "..."
            };
            return keywords.count(name) != 0 || macros.count(name) != 0;
        }

        void register_macro(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements) || elements.size() != 3)
                throw Expander_Error("invalid define-syntax form");
            if (!is_symbol(elements[1]))
                throw Expander_Error("macro name must be a symbol");
            if (elements[2].getType() != Datum_Type::D_Pair)
                throw Expander_Error("define-syntax expects a syntax-rules form");

            std::vector<Datum> rules_form;
            if (!proper_list_elements(elements[2], rules_form) || rules_form.size() < 3 ||
                !is_named_symbol(rules_form[0], "syntax-rules"))
                throw Expander_Error("invalid syntax-rules form");

            std::vector<Datum> literal_datums;
            if (!proper_list_elements(rules_form[1], literal_datums))
                throw Expander_Error("syntax-rules literals must be a proper list");

            Macro macro;
            for (const Datum& literal : literal_datums) {
                if (!is_symbol(literal))
                    throw Expander_Error("syntax-rules literal must be a symbol");
                macro.literals.insert(symbol_name(literal));
            }

            for (std::size_t i = 2; i < rules_form.size(); ++i) {
                std::vector<Datum> rule_parts;
                if (!proper_list_elements(rules_form[i], rule_parts) ||
                    rule_parts.size() != 2)
                    throw Expander_Error("each syntax-rules rule needs a pattern and a template");
                if (rule_parts[0].getType() != Datum_Type::D_Pair)
                    throw Expander_Error("macro pattern must be a list");
                const auto pattern_pair =
                    std::static_pointer_cast<PairDatum>(rule_parts[0].base);
                macro.rules.push_back(Rule{pattern_pair->value.second, rule_parts[1]});
            }

            macros.insert_or_assign(symbol_name(elements[1]), std::move(macro));
        }

        [[nodiscard]] Datum expand_macro(const Macro& macro, const Datum& call)
        {
            const auto call_pair = std::static_pointer_cast<PairDatum>(call.base);
            const Datum& call_tail = call_pair->value.second;
            for (const Rule& rule : macro.rules) {
                auto bindings = match_pattern(rule.pattern_tail, call_tail, macro.literals,
                                              Bindings{});
                if (bindings) {
                    std::unordered_map<std::string, std::string> renames;
                    return instantiate(rule.template_datum, *bindings, false, renames);
                }
            }
            throw Expander_Error("macro call does not match any syntax-rules pattern");
        }

        void collect_bound_symbols(const Datum& tmpl, const Bindings& bindings,
                                   std::unordered_set<std::string>& names) const
        {
            if (is_symbol(tmpl)) {
                const std::string name = symbol_name(tmpl);
                if (bindings.count(name))
                    names.insert(name);
                return;
            }
            if (tmpl.getType() != Datum_Type::D_Pair)
                return;
            const auto pair = std::static_pointer_cast<PairDatum>(tmpl.base);
            collect_bound_symbols(pair->value.first, bindings, names);
            collect_bound_symbols(pair->value.second, bindings, names);
        }

        [[nodiscard]] Datum instantiate(const Datum& tmpl, const Bindings& bindings,
                                        bool quoted,
                                        std::unordered_map<std::string, std::string>& renames)
        {
            const Datum_Type type = tmpl.getType();
            if (type == Datum_Type::D_Symbol) {
                const std::string name = symbol_name(tmpl);
                if (name == "...")
                    throw Expander_Error("misplaced ellipsis in macro template");
                const auto found = bindings.find(name);
                if (found != bindings.end()) {
                    if (found->second.is_repeated)
                        throw Expander_Error("pattern variable '" + name +
                                             "' used without matching ellipsis");
                    return found->second.value;
                }
                if (quoted || is_syntactic_name(name))
                    return tmpl;
                const auto rename = renames.find(name);
                if (rename != renames.end())
                    return make_symbol(rename->second);
                const std::string introduced = fresh_name(name);
                renames.emplace(name, introduced);
                aliases.insert_or_assign(introduced, name);
                return make_symbol(introduced);
            }
            if (type != Datum_Type::D_Pair)
                return tmpl;

            const auto pair = std::static_pointer_cast<PairDatum>(tmpl.base);
            if (!quoted && is_named_symbol(pair->value.first, "quote"))
                return make_pair(make_symbol("quote"),
                                 instantiate(pair->value.second, bindings, true, renames));

            std::vector<ListItem> items;
            Datum tail = make_nil();
            split_list_items(tmpl, items, tail);
            std::vector<Datum> output;
            for (const ListItem& item : items) {
                if (!item.ellipsis) {
                    output.push_back(instantiate(item.item, bindings, quoted, renames));
                    continue;
                }
                std::unordered_set<std::string> names;
                collect_bound_symbols(item.item, bindings, names);
                std::optional<std::size_t> count;
                for (const std::string& name : names) {
                    const Binding& binding = bindings.at(name);
                    if (!binding.is_repeated)
                        continue;
                    const std::size_t length = binding.elements.size();
                    if (!count)
                        count = length;
                    else if (*count != length)
                        throw Expander_Error("ellipsis variables have different lengths");
                }
                if (!count)
                    throw Expander_Error("ellipsis has no repeated pattern variable");
                for (std::size_t i = 0; i < *count; ++i) {
                    Bindings selected = bindings;
                    for (const std::string& name : names) {
                        Binding& binding = selected.at(name);
                        if (binding.is_repeated) {
                            const Binding chosen = binding.elements[i];
                            binding = chosen;
                        }
                    }
                    output.push_back(instantiate(item.item, selected, quoted, renames));
                }
            }
            Datum result = instantiate(tail, bindings, quoted, renames);
            for (auto it = output.rbegin(); it != output.rend(); ++it)
                result = make_pair(*it, result);
            return result;
        }

        [[nodiscard]] Datum expand_let(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements) || elements.size() < 3)
                throw Expander_Error("invalid let form");
            std::vector<Datum> clauses;
            if (!proper_list_elements(elements[1], clauses))
                throw Expander_Error("let bindings must be a proper list");

            std::vector<Datum> names;
            std::vector<Datum> initializers;
            for (const Datum& clause : clauses) {
                std::vector<Datum> parts;
                if (!proper_list_elements(clause, parts) || parts.size() != 2 ||
                    !is_symbol(parts[0]))
                    throw Expander_Error("invalid let binding");
                names.push_back(make_symbol(symbol_name(parts[0])));
                initializers.push_back(parts[1]);
            }

            std::vector<Datum> lambda_parts;
            lambda_parts.push_back(make_symbol("lambda"));
            lambda_parts.push_back(make_list(names));
            for (std::size_t i = 2; i < elements.size(); ++i)
                lambda_parts.push_back(elements[i]);

            std::vector<Datum> call_parts;
            call_parts.push_back(make_list(lambda_parts));
            call_parts.insert(call_parts.end(), initializers.begin(), initializers.end());
            return make_list(call_parts);
        }

        [[nodiscard]] Datum expand_letrec(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements) || elements.size() < 3)
                throw Expander_Error("invalid letrec form");
            std::vector<Datum> clauses;
            if (!proper_list_elements(elements[1], clauses))
                throw Expander_Error("letrec bindings must be a proper list");

            std::vector<Datum> placeholders;
            std::vector<Datum> assignments;
            for (const Datum& clause : clauses) {
                std::vector<Datum> parts;
                if (!proper_list_elements(clause, parts) || parts.size() != 2 ||
                    !is_symbol(parts[0]))
                    throw Expander_Error("invalid letrec binding");
                const Datum name = make_symbol(symbol_name(parts[0]));
                placeholders.push_back(make_list({name, make_boolean(false)}));
                assignments.push_back(make_list({make_symbol("set!"), name, parts[1]}));
            }

            std::vector<Datum> let_form;
            let_form.push_back(make_symbol("let"));
            let_form.push_back(make_list(placeholders));
            let_form.insert(let_form.end(), assignments.begin(), assignments.end());
            for (std::size_t i = 2; i < elements.size(); ++i)
                let_form.push_back(elements[i]);
            return make_list(let_form);
        }

        [[nodiscard]] Datum build_cond(const std::vector<Datum>& clauses)
        {
            if (clauses.empty())
                return make_list({make_symbol("if"), make_boolean(false),
                                  make_boolean(false)});

            std::vector<Datum> parts;
            if (!proper_list_elements(clauses[0], parts) || parts.empty())
                throw Expander_Error("invalid cond clause");

            if (is_named_symbol(parts[0], "else")) {
                if (clauses.size() != 1)
                    throw Expander_Error("else must be the last cond clause");
                if (parts.size() < 2)
                    throw Expander_Error("cond else clause needs at least one expression");
                std::vector<Datum> begin_parts;
                begin_parts.push_back(make_symbol("begin"));
                for (std::size_t i = 1; i < parts.size(); ++i)
                    begin_parts.push_back(parts[i]);
                return make_list(begin_parts);
            }

            std::vector<Datum> rest(clauses.begin() + 1, clauses.end());
            const Datum rest_form = build_cond(rest);
            const Datum test = parts[0];

            if (parts.size() == 1) {
                const std::string temporary = fresh_name("cond-tmp");
                const Datum temp_symbol = make_symbol(temporary);
                const Datum binding = make_list({temp_symbol, test});
                const Datum branch = make_list(
                    {make_symbol("if"), temp_symbol, temp_symbol, rest_form});
                return make_list({make_symbol("let"), make_list({binding}), branch});
            }

            if (is_named_symbol(parts[1], "=>")) {
                if (parts.size() != 3)
                    throw Expander_Error("cond => clause needs exactly one procedure expression");
                const std::string temporary = fresh_name("cond-tmp");
                const Datum temp_symbol = make_symbol(temporary);
                const Datum binding = make_list({temp_symbol, test});
                const Datum branch = make_list(
                    {make_symbol("if"), temp_symbol,
                     make_list({parts[2], temp_symbol}), rest_form});
                return make_list({make_symbol("let"), make_list({binding}), branch});
            }

            std::vector<Datum> begin_parts;
            begin_parts.push_back(make_symbol("begin"));
            for (std::size_t i = 1; i < parts.size(); ++i)
                begin_parts.push_back(parts[i]);
            return make_list({make_symbol("if"), test, make_list(begin_parts), rest_form});
        }

        [[nodiscard]] Datum expand_cond(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements))
                throw Expander_Error("invalid cond form");
            std::vector<Datum> clauses(elements.begin() + 1, elements.end());
            return build_cond(clauses);
        }

        [[nodiscard]] Datum expand_and(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements))
                throw Expander_Error("invalid and form");
            if (elements.size() == 1)
                return make_boolean(true);
            if (elements.size() == 2)
                return elements[1];
            std::vector<Datum> rest;
            rest.push_back(make_symbol("and"));
            for (std::size_t i = 2; i < elements.size(); ++i)
                rest.push_back(elements[i]);
            return make_list({make_symbol("if"), elements[1], make_list(rest),
                              make_boolean(false)});
        }

        [[nodiscard]] Datum expand_or(const Datum& datum)
        {
            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements))
                throw Expander_Error("invalid or form");
            if (elements.size() == 1)
                return make_boolean(false);
            if (elements.size() == 2)
                return elements[1];
            std::vector<Datum> rest;
            rest.push_back(make_symbol("or"));
            for (std::size_t i = 2; i < elements.size(); ++i)
                rest.push_back(elements[i]);
            const Datum temp_symbol = make_symbol(fresh_name("or-tmp"));
            return make_list({make_symbol("let"),
                              make_list({make_list({temp_symbol, elements[1]})}),
                              make_list({make_symbol("if"), temp_symbol, temp_symbol,
                                         make_list(rest)})});
        }

        [[nodiscard]] Datum expand_expr(const Datum& datum)
        {
            if (datum.getType() != Datum_Type::D_Pair)
                return datum;

            const auto pair = std::static_pointer_cast<PairDatum>(datum.base);
            const Datum& head = pair->value.first;

            if (is_symbol(head)) {
                const std::string name = symbol_name(head);
                if (name == "quote")
                    return datum;
                const auto macro = macros.find(name);
                if (macro != macros.end())
                    return expand_expr(expand_macro(macro->second, datum));
                if (name == "let")
                    return expand_expr(expand_let(datum));
                if (name == "letrec")
                    return expand_expr(expand_letrec(datum));
                if (name == "cond")
                    return expand_expr(expand_cond(datum));
                if (name == "and")
                    return expand_expr(expand_and(datum));
                if (name == "or")
                    return expand_expr(expand_or(datum));
                if (name == "define-syntax")
                    throw Expander_Error("define-syntax is only allowed at top level");

                std::vector<Datum> elements;
                if (!proper_list_elements(datum, elements))
                    return datum;

                if (name == "lambda") {
                    std::vector<Datum> rebuilt;
                    rebuilt.push_back(elements[0]);
                    if (elements.size() > 1)
                        rebuilt.push_back(elements[1]);
                    for (std::size_t i = 2; i < elements.size(); ++i)
                        rebuilt.push_back(expand_expr(elements[i]));
                    return make_list(rebuilt);
                }
                if (name == "define") {
                    std::vector<Datum> rebuilt;
                    rebuilt.push_back(elements[0]);
                    if (elements.size() > 1) {
                        if (elements[1].getType() == Datum_Type::D_Pair)
                            rebuilt.push_back(elements[1]);
                        else
                            rebuilt.push_back(expand_expr(elements[1]));
                    }
                    for (std::size_t i = 2; i < elements.size(); ++i)
                        rebuilt.push_back(expand_expr(elements[i]));
                    return make_list(rebuilt);
                }
            }

            std::vector<Datum> elements;
            if (!proper_list_elements(datum, elements))
                return datum;
            std::vector<Datum> rebuilt;
            rebuilt.reserve(elements.size());
            for (const Datum& element : elements)
                rebuilt.push_back(expand_expr(element));
            return make_list(rebuilt);
        }
    };
}

namespace Expander {
    struct Expander::Impl : Engine {};

    Expander::Expander() : impl_(std::make_unique<Impl>()) {}
    Expander::~Expander() = default;
    Expander::Expander(Expander&&) noexcept = default;
    Expander& Expander::operator=(Expander&&) noexcept = default;

    std::optional<Datum_Utility::Datum>
    Expander::expand_top_level(const Datum_Utility::Datum& datum)
    {
        return impl_->expand_top_level(datum);
    }

    void Expander::register_aliases(Frame::CompileEnv& environment) const
    {
        impl_->register_aliases(environment);
    }
}
