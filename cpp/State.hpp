#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>
#include "ProblemData.hpp"

/**
 * @file State.hpp
 * @brief The belief representation: what the agent knows about every fact.
 */

/**
 * A fact that became unknown because a conditional effect's condition was
 * unknown when the action ran (see ActionApplier). If the fact is observed
 * later, the observation tells something about the condition.
 *
 * `unknown_literals` are the condition literals that were themselves unknown
 * at that time, as (fact id, required value). The condition's other literals
 * were already true, since an AND with a FALSE operand would have been FALSE.
 */
struct ConditionalProvenance {
    std::vector<std::pair<int, bool>> unknown_literals;
    bool effect_value{false};

    bool operator==(const ConditionalProvenance& other) const {
        return unknown_literals == other.unknown_literals &&
               effect_value == other.effect_value;
    }
};

/**
 * A belief: for every fact, TRUE, FALSE or UNKNOWN.
 *
 * Stored as two bitsets: bit i of `known_mask` says whether fact i is known,
 * bit i of `value_mask` holds its value when known (and is 0 otherwise).
 * The belief only records what holds in EVERY world the agent considers
 * possible; relationships between facts are recovered from the history when
 * needed (BeliefState, Z3BMCManager).
 */
class PartiallySpecifiedState {
public:
    std::vector<uint64_t> known_mask;
    std::vector<uint64_t> value_mask;
    std::vector<uint64_t> known_function_mask;
    std::vector<double> function_values;

    /** Pending conditional-effect provenance, keyed by the effect's fact id. */
    std::unordered_map<int, ConditionalProvenance> pending_provenance;

    /**
     * Bit c set: initial-state constraint c (see ProblemDef::oneofs and
     * or_clauses) may no longer hold, because an action that can falsify it
     * has (possibly) run. Only unbroken constraints are used for deductions.
     */
    std::vector<uint64_t> broken_constraints;

    PartiallySpecifiedState() = default;

    /** A belief where every fact is unknown. */
    PartiallySpecifiedState(int total_predicates, int total_functions = 0) {
        int blocks = (total_predicates / 64) + 1;
        known_mask.assign(blocks, 0ULL);
        value_mask.assign(blocks, 0ULL);

        int func_blocks = (total_functions / 64) + 1;
        known_function_mask.assign(func_blocks, 0ULL);
        function_values.assign(total_functions, 0.0);
    }

    // --- Facts ---------------------------------------------------------------

    bool is_true(int id) const {
        return (known_mask[id / 64] & (1ULL << (id % 64))) &&
               (value_mask[id / 64] & (1ULL << (id % 64)));
    }

    bool is_false(int id) const {
        uint64_t bit = 1ULL << (id % 64);
        return (known_mask[id / 64] & bit) && !(value_mask[id / 64] & bit);
    }

    bool is_unknown(int id) const {
        return !(known_mask[id / 64] & (1ULL << (id % 64)));
    }

    /** Makes a fact known. Leaves any provenance for it in place, so an observation can still use it. */
    void set_known_value(int id, bool value) {
        known_mask[id / 64] |= (1ULL << (id % 64));
        if (value)
            value_mask[id / 64] |= (1ULL << (id % 64));
        else
            value_mask[id / 64] &= ~(1ULL << (id % 64));
    }

    /** Makes a fact unknown and discards any older provenance for it. */
    void set_unknown(int id) {
        uint64_t bit = 1ULL << (id % 64);
        known_mask[id / 64] &= ~bit;
        value_mask[id / 64] &= ~bit;
        if (!pending_provenance.empty()) pending_provenance.erase(id);
    }

    // --- Numeric functions ---------------------------------------------------------

    void set_function_value(int id, double val) {
        known_function_mask[id / 64] |= (1ULL << (id % 64));
        function_values[id] = val;
    }

    /** NaN if the value is unknown. */
    double get_function_value(int id) const {
        if (known_function_mask[id / 64] & (1ULL << (id % 64))) {
            return function_values[id];
        }
        return std::numeric_limits<double>::quiet_NaN();
    }

    /** Arithmetic on an unknown value leaves it unknown; ASSIGN always makes it known. */
    void apply_numeric_effect(const NumericEffect& eff) {
        uint64_t bit = 1ULL << (eff.function_id % 64);
        bool is_known = known_function_mask[eff.function_id / 64] & bit;
        if (!is_known && eff.op != NumericOp::ASSIGN) {
            return;
        }
        if (eff.op == NumericOp::ASSIGN) {
            set_function_value(eff.function_id, eff.value);
        } else if (eff.op == NumericOp::INCREASE) {
            function_values[eff.function_id] += eff.value;
        } else if (eff.op == NumericOp::DECREASE) {
            function_values[eff.function_id] -= eff.value;
        }
    }

    // --- Initial-state constraints ---------------------------------------------------

    void mark_constraint_broken(int c) {
        size_t w = static_cast<size_t>(c) / 64;
        if (broken_constraints.size() <= w) broken_constraints.resize(w + 1, 0ULL);
        broken_constraints[w] |= (1ULL << (c % 64));
    }

    bool is_constraint_broken(int c) const {
        size_t w = static_cast<size_t>(c) / 64;
        return w < broken_constraints.size() && (broken_constraints[w] & (1ULL << (c % 64)));
    }

    /** Equal sets of broken constraints (trailing zero words are ignored). */
    bool same_broken_constraints(const PartiallySpecifiedState& other) const {
        size_t n = std::max(broken_constraints.size(), other.broken_constraints.size());
        for (size_t i = 0; i < n; ++i) {
            uint64_t a = i < broken_constraints.size() ? broken_constraints[i] : 0ULL;
            uint64_t b = i < other.broken_constraints.size() ? other.broken_constraints[i] : 0ULL;
            if (a != b) return false;
        }
        return true;
    }

    // --- Conditional provenance ------------------------------------------------------

    /** Discards the provenance of a fact. */
    void clear_provenance(int id) {
        if (!pending_provenance.empty()) pending_provenance.erase(id);
    }

    /**
     * Discards every provenance entry whose condition mentions `id`: an
     * action changed that fact, so the recorded condition describes an older
     * value of it.
     */
    void drop_provenance_mentioning(int id) {
        if (pending_provenance.empty()) return;
        for (auto it = pending_provenance.begin(); it != pending_provenance.end(); ) {
            bool mentions = false;
            for (const auto& lit : it->second.unknown_literals) {
                if (lit.first == id) { mentions = true; break; }
            }
            it = mentions ? pending_provenance.erase(it) : std::next(it);
        }
    }

    /**
     * Records that `effect_fact_id` became unknown and would have been
     * `effect_value` if all of `unknown_literals` held. Nothing is recorded
     * for an empty literal list.
     */
    void record_conditional_provenance(int effect_fact_id, std::vector<std::pair<int, bool>> unknown_literals, bool effect_value) {
        if (unknown_literals.empty()) return;
        pending_provenance[effect_fact_id] = ConditionalProvenance{std::move(unknown_literals), effect_value};
    }

    /**
     * Deduces condition literals from effect facts that are now known
     * (call after an observation):
     *  - the fact has the effect's value: the condition held, so every pending
     *    literal held;
     *  - it has the other value: the condition failed. With one pending
     *    literal, that literal was false; with several, which one failed is
     *    unknown and nothing is deduced.
     * Repeats until nothing changes (one deduction can resolve another entry).
     * Only effect -> condition: a known condition is not used to resolve the
     * effect forward, because the condition's fact may have changed since.
     * Returns whether anything was deduced.
     */
    bool apply_provenance_deductions() {
        if (pending_provenance.empty()) return false;
        bool any_changed = false;
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto it = pending_provenance.begin(); it != pending_provenance.end(); ) {
                int effect_fact_id = it->first;
                if (is_unknown(effect_fact_id)) {
                    ++it;
                    continue;
                }
                ConditionalProvenance prov = it->second;
                it = pending_provenance.erase(it);
                bool observed = is_true(effect_fact_id);
                if (observed == prov.effect_value) {
                    for (const auto& lit : prov.unknown_literals) {
                        if (is_unknown(lit.first)) {
                            set_known_value(lit.first, lit.second);
                        }
                    }
                } else if (prov.unknown_literals.size() == 1) {
                    const auto& lit = prov.unknown_literals[0];
                    if (is_unknown(lit.first)) {
                        set_known_value(lit.first, !lit.second);
                    }
                }
                changed = true;
                any_changed = true;
            }
        }
        return any_changed;
    }

    // --- Equality ----------------------------------------------------------------------

    /**
     * Two beliefs are equal when they agree on every fact and function, and
     * also on pending provenance and broken constraints: those decide what
     * can still be deduced, so beliefs differing in them are not interchangeable.
     */
    bool operator==(const PartiallySpecifiedState& other) const {
        const std::vector<uint64_t>& comparable_mask = get_global_problem().comparable_mask;
        for (size_t i = 0; i < known_mask.size(); ++i) {
            if ((known_mask[i] & comparable_mask[i]) != (other.known_mask[i] & comparable_mask[i])) return false;
            if ((value_mask[i] & comparable_mask[i]) != (other.value_mask[i] & comparable_mask[i])) return false;
        }
        for (size_t i = 0; i < function_values.size(); ++i) {
            if (function_values[i] != other.function_values[i]) return false;
        }
        if (pending_provenance != other.pending_provenance) return false;
        return same_broken_constraints(other);
    }
};

/** Combines a hash value into a seed. */
inline void hash_combine(std::size_t& seed, std::size_t value) {
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

/** Bit pattern of a double with all NaNs and both zeros made identical, for hashing. */
inline uint64_t canonicalize_double(double val) {
    if (std::isnan(val)) {
        return 0x7FF8000000000000ULL;
    }
    if (val == 0.0) {
        val = 0.0;
    }
    uint64_t bits;
    std::memcpy(&bits, &val, sizeof(bits));
    return bits;
}

/** Hash consistent with PartiallySpecifiedState::operator==. */
struct StateHasher {
    std::size_t operator()(const PartiallySpecifiedState& s) const {
        std::size_t seed = 0;

        const std::vector<uint64_t>& comparable_mask = get_global_problem().comparable_mask;
        for (size_t i = 0; i < s.known_mask.size(); ++i) {
            uint64_t k_block = s.known_mask[i] & comparable_mask[i];
            uint64_t v_block = s.value_mask[i] & k_block;
            hash_combine(seed, std::hash<uint64_t>{}(k_block));
            hash_combine(seed, std::hash<uint64_t>{}(v_block));
        }

        for (size_t i = 0; i < s.function_values.size(); ++i) {
            if (s.known_function_mask[i / 64] & (1ULL << (i % 64))) {
                hash_combine(seed, std::hash<uint64_t>{}(canonicalize_double(s.function_values[i])));
            }
        }

        // Entries are XOR-ed so the result doesn't depend on the map's iteration order.
        std::size_t provenance_seed = 0;
        for (const auto& kv : s.pending_provenance) {
            std::size_t entry_seed = 0;
            hash_combine(entry_seed, std::hash<int>{}(kv.first));
            for (const auto& lit : kv.second.unknown_literals) {
                hash_combine(entry_seed, std::hash<int>{}(lit.first));
                hash_combine(entry_seed, std::hash<bool>{}(lit.second));
            }
            hash_combine(entry_seed, std::hash<bool>{}(kv.second.effect_value));
            provenance_seed ^= entry_seed;
        }
        hash_combine(seed, provenance_seed);

        size_t last = s.broken_constraints.size();
        while (last > 0 && s.broken_constraints[last - 1] == 0ULL) --last;
        for (size_t i = 0; i < last; ++i) {
            hash_combine(seed, std::hash<uint64_t>{}(s.broken_constraints[i]));
        }
        return seed;
    }
};
