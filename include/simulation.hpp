//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#pragma once

#include <vector>
#include <cstdint>
#include <algorithm>
#include <numeric>

#include "portfolio.hpp"
#include "data.hpp"

namespace swr {

enum class Rebalancing : uint64_t { NONE, MONTHLY, YEARLY, THRESHOLD };

enum class Simulation : uint64_t { BACKTESTING, BOOTSTRAPPING, MONTE_CARLO };

enum class WithdrawalMethod : uint64_t {
    STANDARD,      // Withdraw based on the initial portfolio
    CURRENT,       // Withdraw based on the current portfolio
    VANGUARD,      // Vanguard Dynamic Spending strategy
    DIE_WITH_ZERO, // Methodology from the book
    VPW,           // Variable Pecentage Withdrawal (VPW)
    CAPE           // Shiller Cape adjusted withdrawal
};

enum class WithdrawalSelection : uint64_t {
    ALLOCATION, // Withdraw based on the asset allocation
    STOCKS,     // Withdraw only stocks
    BONDS       // Withdraw only bonds
};

enum class Flexibility : uint64_t {
    NONE,      // The default of no spending flexibility
    PORTFOLIO, // The strategy for being flexible when the total portfolio goes down below initial %
    MARKET     // The strategy for being flexible when the the current market is in correction or bear market
};

Rebalancing   parse_rebalance(const std::string& str);
std::ostream& operator<<(std::ostream& out, const Rebalancing& rebalance);
std::ostream& operator<<(std::ostream& out, const WithdrawalMethod& wmethod);
std::ostream& operator<<(std::ostream& out, const WithdrawalSelection& wmethod);

struct context {
    float target_value_ = 0.0f;

    float vanguard_withdrawal  = 0.0f;
    float last_year_withdrawal = 0.0f;

    float cash    = 0.0f;
    float minimum = 0.0f;

    float year_start_value       = 0.0f;
    float year_withdrawn         = 0.0f;
    float last_withdrawal_amount = 0.0f;

    float  withdrawal     = 0.0f;
    size_t withdraw_index = 0;

    float dwz_floor   = 0.0f;
    float dwz_ceiling = 0.0f;

    size_t months       = 0;
    size_t total_months = 0;

    bool  flexible  = false; // true if we had to reduce spending in this simulation
    float hist_high = 0.0f;

    float price_index = 1.0f;

    bool end() const {
        return months == total_months;
    }
};

// A pension received during a part of the simulation, in the money of the start of the simulation.
// The amount follows inflation, like the withdrawals.
struct pension {
    size_t start  = 0;    // First year, from the start of the simulation
    size_t end    = 0;    // Last year (excluded)
    float  amount = 0.0f; // Yearly amount
};

// Money that is invested like the portfolio, but that is only accessible after some time.
// The amount is in the money of the start of the simulation.
struct locked_money {
    size_t months = 0; // The number of months before it is accessible
    float  amount = 0.0f;
};

struct scenario {
    std::vector<swr::allocation> portfolio;
    data_vector                  inflation_data;
    std::vector<data_vector>     values;
    std::vector<bool>            exchange_set;
    std::vector<data_vector>     exchange_rates;
    data_vector                  cape;

    size_t              years;
    float               wr;
    size_t              start_year;
    size_t              end_year;
    float               initial_value      = 1000.0f;
    size_t              withdraw_frequency = 1;
    Rebalancing         rebalance          = Rebalancing::NONE;
    float               threshold          = 0.0f;
    float               fees               = 0.001f; // TER 0.1% = 0.001
    WithdrawalMethod    wmethod            = WithdrawalMethod::STANDARD;
    WithdrawalSelection wselection         = WithdrawalSelection::ALLOCATION;
    float               minimum            = 0.03f; // Minimum of 3% * initial

    float vanguard_max_increase = 0.05f;
    float vanguard_max_decrease = 0.02f;

    // Configuration for CAPE-adjusted withdrawals
    float cape_alpha = 1.0f;
    float cape_beta = 0.5f;

    // By default, simulations can run for ever but the server will set that lower
    size_t timeout_msecs = 0;

    // Configuration for adding cash to the strategy
    float initial_cash = 0.0f;
    bool  cash_simple  = true;

    // Configuration to sustain the capital
    // By default, we can go down all the way to zero
    // Setting it to 1.0f makes it so we sustain the full capital
    float final_threshold = 0.0f;
    bool  final_inflation = true;

    // Configuration for equity glidepaths
    bool  glidepath = false;
    float gp_pass   = 0.0f; // Monthly increase (or decrease)
    float gp_goal   = 0.0f;

    // Configuration for social security
    bool   social_security = false;
    size_t social_delay    = 0;
    float  social_coverage = 0.0f;
    float  social_amount   = 0.0f;

    // Pensions indexed to inflation, there can be several of them
    std::vector<pension> pensions;

    // Money that is not accessible yet, in addition to the initial value.
    // The simulation fails if the portfolio is empty before it is accessible.
    std::vector<locked_money> locked;

    // Configuration for extra income
    bool  extra_income          = false;
    float extra_income_amount   = 0.0f;
    float extra_income_coverage = 0.0f;

    // Configuration for die with zero
    float dwz_floor   = 0.0f;
    float dwz_ceiling = 0.0f;

    // Configuration for flexibility
    Flexibility flexibility             = Flexibility::NONE;
    float       flexibility_threshold_1 = 0.0;
    float       flexibility_threshold_2 = 0.0;
    float       flexibility_change_1    = 0.0;
    float       flexibility_change_2    = 0.0;

    bool   bootstrapping = false;
    size_t simulations   = 10000;

    Simulation simulation        = Simulation::BACKTESTING;
    bool       strict_validation = true;

    bool light_mode = false;

    bool is_failure(const context& context, float current_value) const {
        // If it's not the end, we simply need to not run out of money
        if (!context.end()) {
            return current_value <= 0.0f;
        }

        // If it's the end, we need to respect the threshold
        if (final_inflation) {
            return current_value <= final_threshold * context.target_value_;
        }

        return current_value <= final_threshold * initial_value;
    }
};

std::ostream& operator<<(std::ostream& out, const scenario& scenario);

struct terminal_stats {
    std::vector<float> values;

    float average = 0.0f;
    float median  = 0.0f;
    float best    = 0.0f;
    float worst   = 0.0f;

    size_t best_month  = 0;
    size_t best_year   = 0;
    size_t worst_month = 0;
    size_t worst_year  = 0;

    void record(float value, size_t month, size_t year) {
        if (values.empty() || value > best) {
            best       = value;
            best_month = month;
            best_year  = year;
        }

        if (values.empty() || value < worst) {
            worst       = value;
            worst_month = month;
            worst_year  = year;
        }

        values.push_back(value);
    }


    void compute() {
        if (values.empty()) {
            return;
        }

        // Sort a copy, values must stay in the order of the simulations
        auto sorted = values;
        std::ranges::sort(sorted);

        median  = sorted[sorted.size() / 2];
        average = std::accumulate(sorted.begin(), sorted.end(), 0.0f) / sorted.size();
    }
};

struct spending_stats {
    std::vector<std::vector<float>> values;

    float average = 0.0f;
    float median  = 0.0f;
    float minimum = 0.0f;
    float maximum = 0.0f;

    size_t years_compared      = 0;
    size_t years_large         = 0;
    size_t years_small         = 0;
    size_t years_volatile_up   = 0;
    size_t years_volatile_down = 0;

    void record(float amount, bool new_year) {
        if (new_year) {
            values.back().push_back(amount);
        } else {
            values.back().back() += amount;
        }
    }

    void  compute(size_t years);

    float percentage(size_t count) const {
        return years_compared
            ? 100.0f * static_cast<float>(count) / static_cast<float>(years_compared)
            : 0.0f;
    }
};

struct results {
    size_t successes = 0;
    size_t failures  = 0;

    size_t flexible_successes = 0;
    size_t flexible_failures  = 0;

    float success_rate = 0.0f;

    spending_stats spending_nominal;
    spending_stats spending_real;
    spending_stats spending_rel;

    size_t worst_duration       = 0;
    size_t worst_starting_month = 0;
    size_t worst_starting_year  = 0;

    size_t lowest_eff_wr_year        = 0;
    size_t lowest_eff_wr_start_year  = 0;
    size_t lowest_eff_wr_start_month = 0;
    float  lowest_eff_wr             = 0.0f;

    size_t highest_eff_wr_year        = 0;
    size_t highest_eff_wr_start_year  = 0;
    size_t highest_eff_wr_start_month = 0;
    float  highest_eff_wr             = 0.0f;

    terminal_stats tv;      // In the money of the final year
    terminal_stats tv_real; // In today's money

    float total_withdrawn    = 0;
    float withdrawn_per_year = 0;

    std::string message;
    bool        error = false;

    std::vector<float> flexible;

    void record_failure(size_t months, size_t current_month, size_t current_year) {
        if (!worst_duration || months < worst_duration) {
            worst_duration       = months;
            worst_starting_month = current_month;
            worst_starting_year  = current_year;
        }
    }
};

results simulation(scenario& scenario);

struct graph_results {
    std::vector<float> success_rates; // One per rate, in the same order
    std::string        message;
    bool               error = false;
};

graph_results success_rates(scenario scenario, const std::vector<float>& rates);

size_t simulations_ran();

} // namespace swr
