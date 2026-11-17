#pragma once
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>
#include "State.hpp"

/**
 * @file Evaluator.hpp
 * @brief Three-valued evaluation of RPN formulas against a belief.
 *
 * A formula is a Reverse Polish Notation array: a non-negative token pushes
 * the value of that fact, a negative token is one of the operators below.
 * Values are TRUE, FALSE or UNKNOWN (Kleene logic): AND is FALSE if either
 * side is FALSE, OR is TRUE if either side is TRUE, otherwise UNKNOWN unless
 * both sides are known; NOT keeps UNKNOWN; EQUALS is UNKNOWN if either side is.
 * The empty formula is TRUE.
 */

constexpr int OP_AND = -1;
constexpr int OP_OR = -2;
constexpr int OP_NOT = -3;
constexpr int OP_ONEOF = -4;  ///< Reserved; never produced by the grounder.
constexpr int OP_EQUALS = -5;
constexpr int OP_TRUE = -6;
constexpr int OP_FALSE = -7;

constexpr uint8_t VAL_FALSE = 0;
constexpr uint8_t VAL_TRUE = 1;
constexpr uint8_t VAL_UNKNOWN = 2;

/** How an UNKNOWN result is turned into a yes/no answer. */
enum class EvalMode {
    PESSIMISTIC,  ///< true only if the formula is known TRUE ("is it certain?")
    OPTIMISTIC    ///< true unless the formula is known FALSE ("is it possible?")
};

class Evaluator {
public:
    /** VAL_TRUE, VAL_FALSE or VAL_UNKNOWN. Throws std::runtime_error on a malformed formula. */
    static uint8_t evaluate_rpn_raw(const std::vector<int>& rpn, const PartiallySpecifiedState& state) {
        if (rpn.empty()) return VAL_TRUE;

        uint8_t stack[256];
        int sp = 0;

        for (int token : rpn) {
            if (sp >= 255) throw std::runtime_error("RPN stack overflow");

            if (token >= 0) {
                if (state.is_unknown(token)) stack[sp++] = VAL_UNKNOWN;
                else if (state.is_true(token)) stack[sp++] = VAL_TRUE;
                else stack[sp++] = VAL_FALSE;
            }
            else if (token == OP_TRUE) stack[sp++] = VAL_TRUE;
            else if (token == OP_FALSE) stack[sp++] = VAL_FALSE;
            else if (token == OP_NOT) {
                if (sp < 1) throw std::runtime_error("RPN underflow on OP_NOT");
                uint8_t val = stack[sp - 1];
                if (val == VAL_TRUE) stack[sp - 1] = VAL_FALSE;
                else if (val == VAL_FALSE) stack[sp - 1] = VAL_TRUE;
            }
            else {
                if (sp < 2) throw std::runtime_error("RPN underflow on binary operator");
                uint8_t right = stack[--sp];
                uint8_t left = stack[sp - 1];

                if (token == OP_AND) {
                    if (left == VAL_FALSE || right == VAL_FALSE) stack[sp - 1] = VAL_FALSE;
                    else if (left == VAL_TRUE && right == VAL_TRUE) stack[sp - 1] = VAL_TRUE;
                    else stack[sp - 1] = VAL_UNKNOWN;
                }
                else if (token == OP_OR) {
                    if (left == VAL_TRUE || right == VAL_TRUE) stack[sp - 1] = VAL_TRUE;
                    else if (left == VAL_FALSE && right == VAL_FALSE) stack[sp - 1] = VAL_FALSE;
                    else stack[sp - 1] = VAL_UNKNOWN;
                }
                else if (token == OP_EQUALS) {
                    if (left == VAL_UNKNOWN || right == VAL_UNKNOWN) stack[sp - 1] = VAL_UNKNOWN;
                    else stack[sp - 1] = (left == right) ? VAL_TRUE : VAL_FALSE;
                }
            }
        }
        if (sp != 1) throw std::runtime_error("RPN evaluation left multiple items on stack");
        return stack[0];
    }

    static bool evaluate(const std::vector<int>& rpn, const PartiallySpecifiedState& state, EvalMode mode) {
        uint8_t result = evaluate_rpn_raw(rpn, state);
        if (mode == EvalMode::PESSIMISTIC) return result == VAL_TRUE;
        return result != VAL_FALSE;
    }
};

/**
 * Reads a formula as a plain conjunction of literals.
 *
 * Returns {true, literals} with each literal as (fact id, required value), or
 * {false, {}} if the formula is anything else (OR, EQUALS, FALSE, or NOT of
 * more than one literal). The empty formula is the empty conjunction.
 * Example: [4, 1, OP_NOT, OP_AND] -> {true, {(4, true), (1, false)}}.
 */
inline std::pair<bool, std::vector<std::pair<int, bool>>> flat_conjunction(const std::vector<int>& rpn) {
    if (rpn.empty()) return {true, {}};
    std::vector<std::vector<std::pair<int, bool>>> stack;
    for (int token : rpn) {
        if (token >= 0) {
            stack.push_back({ {token, true} });
        } else if (token == OP_TRUE) {
            stack.push_back({});
        } else if (token == OP_NOT) {
            if (stack.empty()) return {false, {}};
            std::vector<std::pair<int, bool>> top = std::move(stack.back());
            stack.pop_back();
            if (top.size() != 1) return {false, {}};
            top[0].second = !top[0].second;
            stack.push_back(std::move(top));
        } else if (token == OP_AND) {
            if (stack.size() < 2) return {false, {}};
            std::vector<std::pair<int, bool>> right = std::move(stack.back()); stack.pop_back();
            std::vector<std::pair<int, bool>> left = std::move(stack.back()); stack.pop_back();
            left.insert(left.end(), right.begin(), right.end());
            stack.push_back(std::move(left));
        } else {
            return {false, {}};
        }
    }
    if (stack.size() != 1) return {false, {}};
    return {true, std::move(stack.back())};
}
