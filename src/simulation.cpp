//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <algorithm>
#include <random>
#include <iostream>
#include <numeric>
#include <sstream>
#include <cassert>
#include <cmath>
#include <array>
#include <chrono>
#include <utility>

#include "simulation.hpp"
#include "data.hpp"

namespace chr = std::chrono;

namespace {

size_t simulations = 0;

struct rate_search {
    const std::vector<float>& rates;
    std::vector<size_t>       successes;
    size_t                    periods = 0;
    size_t                    previous = 0;
};

// In percent
constexpr const float monthly_rebalancing_cost   = 0.005;
constexpr const float yearly_rebalancing_cost    = 0.01;
constexpr const float threshold_rebalancing_cost = 0.01;

bool valid_year(const swr::data_vector& data, size_t year) {
    return year >= data.front().year && year <= data.back().year;
}

template <size_t N>
auto current_value(const std::array<float, N>& current_values) {
    float value = 0.0f;
    for (size_t i = 0; i < N; ++i) {
        value += current_values[i];
    }
    return value;
}

template <size_t N>
bool glidepath(swr::scenario& scenario, swr::context& context, std::array<float, N>& current_values) {
    if (scenario.glidepath) {
        // Check if we have already reached the target
        if (scenario.portfolio[0].allocation_ == scenario.gp_goal) {
            return true;
        }

        scenario.portfolio[0].allocation_ += scenario.gp_pass;
        scenario.portfolio[1].allocation_ -= scenario.gp_pass;

        // Acount for float inaccuracies
        if (scenario.gp_pass > 0.0f && scenario.portfolio[0].allocation_ > scenario.gp_goal) {
            scenario.portfolio[0].allocation_ = scenario.gp_goal;
            scenario.portfolio[1].allocation_ = 100.0f - scenario.gp_goal;
        } else if (scenario.gp_pass < 0.0f && scenario.portfolio[0].allocation_ < scenario.gp_goal) {
            scenario.portfolio[0].allocation_ = scenario.gp_goal;
            scenario.portfolio[1].allocation_ = 100.0f - scenario.gp_goal;
        }

        // If rebalancing is not monthly, we do a rebalancing ourselves
        // Otherwise, it will be done as the next step
        if (scenario.rebalance == swr::Rebalancing::NONE) {
            // Pay the fees
            for (size_t i = 0; i < N; ++i) {
                current_values[i] *= 1.0f - monthly_rebalancing_cost / 100.0f;
            }

            const auto total_value = current_value(current_values);

            // Fees can cause failure
            if (scenario.is_failure(context, total_value)) {
                return false;
            }

            for (size_t i = 0; i < N; ++i) {
                current_values[i] = total_value * (scenario.portfolio[i].allocation_ / 100.0f);
            }
        }
    }

    return true;
}

template <size_t N>
bool monthly_rebalance(const swr::scenario& scenario, swr::context& context, std::array<float, N>& current_values) {
    // Nothing to rebalance if we have a single asset
    if constexpr (N == 1) {
        return true;
    }

    // Monthly Rebalance if necessary
    if (scenario.rebalance == swr::Rebalancing::MONTHLY) {
        // Pay the fees
        for (size_t i = 0; i < N; ++i) {
            current_values[i] *= 1.0f - monthly_rebalancing_cost / 100.0f;
        }

        const auto total_value = current_value(current_values);

        // Fees can cause failure
        if (scenario.is_failure(context, total_value)) {
            return false;
        }

        for (size_t i = 0; i < N; ++i) {
            current_values[i] = total_value * (scenario.portfolio[i].allocation_ / 100.0f);
        }
    }

    // Threshold Rebalance if necessary
    if (scenario.rebalance == swr::Rebalancing::THRESHOLD) {
        bool rebalance = false;

        {
            const auto total_value = current_value(current_values);
            for (size_t i = 0; i < N; ++i) {
                if (std::abs((scenario.portfolio[i].allocation_ / 100.0f) - current_values[i] / total_value) >= scenario.threshold) {
                    rebalance = true;
                    break;
                }
            }
        }

        if (rebalance) {
            // Pay the fees
            for (size_t i = 0; i < N; ++i) {
                current_values[i] *= 1.0f - threshold_rebalancing_cost / 100.0f;
            }

            // We need to recompute the total value after the fees
            const auto total_value = current_value(current_values);

            // Fees can cause failure
            if (scenario.is_failure(context, total_value)) {
                return false;
            }

            for (size_t i = 0; i < N; ++i) {
                current_values[i] = total_value * (scenario.portfolio[i].allocation_ / 100.0f);
            }
        }
    }

    return true;
}

template <size_t N>
bool yearly_rebalance(const swr::scenario& scenario, swr::context& context, std::array<float, N>& current_values) {
    // Nothing to rebalance if we have a single asset
    if constexpr (N == 1) {
        return true;
    }

    // Yearly Rebalance if necessary
    if (scenario.rebalance == swr::Rebalancing::YEARLY) {
        // Pay the fees
        for (size_t i = 0; i < N; ++i) {
            current_values[i] *= 1.0f - yearly_rebalancing_cost / 100.0f;
        }

        const auto total_value = current_value(current_values);

        // Fees can cause failure
        if (scenario.is_failure(context, total_value)) {
            return false;
        }

        for (size_t i = 0; i < N; ++i) {
            current_values[i] = total_value * (scenario.portfolio[i].allocation_ / 100.0f);
        }
    }

    return true;
}

template <size_t N>
bool pay_fees(const swr::scenario& scenario, swr::context& context, std::array<float, N>& current_values) {
    // Simulate TER
    if (scenario.fees > 0.0f) {
        for (size_t i = 0; i < N; ++i) {
            current_values[i] *= 1.0f - (scenario.fees / 12.0f);
        }

        // TER can cause failure
        if (scenario.is_failure(context, current_value(current_values))) {
            return false;
        }
    }

    return true;
}

template <size_t N>
bool withdraw(const swr::scenario& scenario, swr::context& context, std::array<float, N>& current_values, const std::array<float, N>& market_values, swr::data_vector::iterator cape) {
    if ((context.months - 1) % scenario.withdraw_frequency == 0) {
        const auto total_value = current_value(current_values);

        auto periods = scenario.withdraw_frequency;
        if ((context.months - 1) + scenario.withdraw_frequency > context.total_months) {
            periods = context.total_months - (context.months - 1);
        }

        float withdrawal_amount = 0;

        // Compute the withdrawal amount based on the withdrawal strategy
        if (scenario.wmethod == swr::WithdrawalMethod::STANDARD) {
            withdrawal_amount = context.withdrawal / (12.0f / periods);

            if (scenario.flexibility == swr::Flexibility::PORTFOLIO) {
                if (total_value < scenario.flexibility_threshold_2 * scenario.initial_value) {
                    withdrawal_amount *= scenario.flexibility_change_2;
                    context.flexible = true;
                } else if (total_value < scenario.flexibility_threshold_1 * scenario.initial_value) {
                    withdrawal_amount *= scenario.flexibility_change_1;
                    context.flexible = true;
                }
            } else if (scenario.flexibility == swr::Flexibility::MARKET) {
                const auto market_value = current_value(market_values);

                if (market_value > context.hist_high) {
                    context.hist_high = market_value;
                }

                if (market_value < scenario.flexibility_threshold_2 * context.hist_high) {
                    withdrawal_amount *= scenario.flexibility_change_2;
                    context.flexible = true;
                } else if (market_value < scenario.flexibility_threshold_1 * context.hist_high) {
                    withdrawal_amount *= scenario.flexibility_change_1;
                    context.flexible = true;
                }
            }
        } else if (scenario.wmethod == swr::WithdrawalMethod::CURRENT) {
            withdrawal_amount = (total_value * (scenario.wr / 100.0f)) / (12.0f / periods);

            // Make sure, we don't go below the minimum
            withdrawal_amount = std::max(withdrawal_amount, context.minimum / (12.0f / periods));
        } else if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
            // Use the method from ERN
            // alpha is a percentage
            // beta is an absolute value
            const float adjusted = 1.0f / cape->value;
            withdrawal_amount = (total_value * (scenario.cape_alpha / 100.0f + scenario.cape_beta * adjusted)) / (12.0f / periods);

            // Make sure, we don't go below the minimum
            withdrawal_amount = std::max(withdrawal_amount, context.minimum / (12.0f / periods));
        } else if (scenario.wmethod == swr::WithdrawalMethod::DIE_WITH_ZERO) {
            const auto year            = context.months / 12;
            const auto remaining_years = scenario.years - year;
            const auto base_withdrawal = remaining_years ? total_value / remaining_years : total_value;

            float health_factor = 1.0f;
            if (year <= scenario.years * 0.40f) {
                health_factor = 1.5f;
            } else if (year < scenario.years * 0.80f) {
                const auto progress = (year - (scenario.years * 0.40f)) / (scenario.years * 0.40);
                health_factor       = 1.0f - (progress * 0.4f);
            }

            auto adjusted = base_withdrawal * health_factor;

            if (adjusted < context.dwz_floor) {
                adjusted = context.dwz_floor;
            } else if (adjusted > context.dwz_ceiling) {
                adjusted = context.dwz_ceiling;
            }

            withdrawal_amount = adjusted / (12.0f / periods);
        } else if (scenario.wmethod == swr::WithdrawalMethod::VPW) {
            const auto year = (context.months - 1) / 12; // The months start at 1
            const auto n    = scenario.years - year;

            float base_withdrawal = total_value;
            if (n > 1) {
                const float r = 0.05;

                // The payment of an annuity over n years, paid at the start of each year
                const float factor = (r / (1.0f + r)) / (1.0f - std::powf(1.0f + r, -static_cast<float>(n)));
                base_withdrawal    = total_value * factor;
            }

            auto adjusted = base_withdrawal;
            if (adjusted < context.dwz_floor) {
                adjusted = context.dwz_floor;
            } else if (adjusted > context.dwz_ceiling) {
                adjusted = context.dwz_ceiling;
            }

            withdrawal_amount = adjusted / (12.0f / periods);
        } else if (scenario.wmethod == swr::WithdrawalMethod::VANGUARD) {
            // Compute the withdrawal for the year

            if (context.months == 1) {
                context.vanguard_withdrawal  = total_value * (scenario.wr / 100.0f);
                context.last_year_withdrawal = context.vanguard_withdrawal;
            } else if ((context.months - 1) % 12 == 0) {
                context.last_year_withdrawal = context.vanguard_withdrawal;
                context.vanguard_withdrawal  = total_value * (scenario.wr / 100.0f);

                // Don't go over a given maximum decrease or increase
                if (context.vanguard_withdrawal > (1.0f + scenario.vanguard_max_increase) * context.last_year_withdrawal) {
                    context.vanguard_withdrawal = (1.0f + scenario.vanguard_max_increase) * context.last_year_withdrawal;
                } else if (context.vanguard_withdrawal < (1.0f - scenario.vanguard_max_decrease) * context.last_year_withdrawal) {
                    context.vanguard_withdrawal = (1.0f - scenario.vanguard_max_decrease) * context.last_year_withdrawal;
                }
            }

            // The base amount to withdraw
            withdrawal_amount = context.vanguard_withdrawal / (12.0f / periods);

            // Make sure, we don't go over the minimum
            withdrawal_amount = std::max(withdrawal_amount, context.minimum / (12.0f / periods));
        }

        // Social security means we have less to withdraw
        if (scenario.social_security) {
            if ((context.months / 12.0f) >= scenario.social_delay) {
                withdrawal_amount -= (scenario.social_coverage * withdrawal_amount);
                withdrawal_amount -= scenario.social_amount / (12.0f / periods);
            }
        }

        // Same for the indexed pensions
        for (const auto& pension : scenario.pensions) {
            const auto year = (context.months - 1) / 12; // The months start at 1
            if (year >= pension.start && year < pension.end) {
                withdrawal_amount -= context.price_index * pension.amount / (12.0f / periods);
            }
        }

        // Extra income (without delay) means we have less to withdraw
        if (scenario.extra_income) {
            withdrawal_amount -= scenario.extra_income_coverage * (scenario.initial_value * (scenario.wr / 100.0f) / (12.0f / periods));
            withdrawal_amount -= scenario.extra_income_amount / (12.0f / periods);
        }

        // Note: We divide by periods so that we can properly record "monthly" spending
        context.last_withdrawal_amount = withdrawal_amount / periods;

        // If we are not withdrawing anything, we return early
        if (withdrawal_amount <= 0.0f) {
            return true;
        }

        auto eff_wr = withdrawal_amount / context.year_start_value;

        // Strategies with cash
        if (scenario.cash_simple || ((eff_wr * 100.0f) >= (scenario.wr / 12.0f))) {
            // First, withdraw from cash if possible
            if (context.cash > 0.0f) {
                if (withdrawal_amount <= context.cash) {
                    context.year_withdrawn += withdrawal_amount;
                    context.cash -= withdrawal_amount;
                    withdrawal_amount = 0.0f;
                } else {
                    context.year_withdrawn += context.cash;
                    withdrawal_amount -= context.cash;
                    context.cash = 0.0f;
                }
            }

            // Check whether we reduced the withdrawal to zero
            if (withdrawal_amount <= 0.0f) {
                return true;
            }
        }

        switch (scenario.wselection) {
        case swr::WithdrawalSelection::ALLOCATION: {
            for (auto& value : current_values) {
                value = std::max(0.0f, value - (value / total_value) * withdrawal_amount);
            }
            break;
        }

        case swr::WithdrawalSelection::STOCKS:
            [[fallthrough]];
        case swr::WithdrawalSelection::BONDS: {
            if (current_values[context.withdraw_index] > withdrawal_amount) {
                current_values[context.withdraw_index] -= withdrawal_amount;
            } else {
                const auto leftover                    = withdrawal_amount - current_values[context.withdraw_index];
                const auto other_index                 = context.withdraw_index == 1 ? 0 : 1;
                current_values[context.withdraw_index] = 0;
                current_values[other_index]            = std::max(0.0f, current_values[other_index] - leftover);
            }
        }
        }

        // Check for failure after the withdrawal
        if (scenario.is_failure(context, current_value(current_values))) {
            context.year_withdrawn += total_value;
            return false;
        }

        context.year_withdrawn += withdrawal_amount;
    }

    return true;
}

template <size_t N>
using data_vector_array = std::array<swr::data_vector::iterator, N>;

template <size_t N>
void swr_simulation_period(swr::results&              res,
                           swr::scenario&             scenario,
                           size_t                     withdraw_index,
                           size_t                     current_year,
                           size_t                     current_month,
                           data_vector_array<N>       start_returns,
                           data_vector_array<N>       start_exchanges,
                           swr::data_vector::iterator start_inflation,
                           swr::data_vector::iterator start_cape
                           ) {
    data_vector_array<N> returns;
    data_vector_array<N> exchanges;

    res.spending_nominal.values.emplace_back();
    res.spending_real.values.emplace_back();
    res.spending_rel.values.emplace_back();

    swr::context context;
    context.months         = 1;
    context.total_months   = scenario.years * 12;
    context.withdraw_index = withdraw_index;

    // The amount of money withdrawn per year (STANDARD method)
    context.withdrawal = scenario.initial_value * (scenario.wr / 100.0f);

    // The minimum amount of money withdraw (CURRENT method)
    context.minimum = scenario.initial_value * scenario.minimum;

    // The amount of cash available
    context.cash = scenario.initial_cash;

    // Used for the target threshold
    context.target_value_ = scenario.initial_value;

    // Use for Die With Zero
    context.dwz_floor   = scenario.dwz_floor;
    context.dwz_ceiling = scenario.dwz_ceiling;

    const size_t end_year  = current_year + (current_month - 1 + context.total_months - 1) / 12;
    const size_t end_month = 1 + ((current_month - 1) + (context.total_months - 1) % 12) % 12;

    // Reset the allocation for the context
    for (auto& asset : scenario.portfolio) {
        asset.allocation_ = asset.allocation;
    }

    std::array<float, N> current_values{};
    std::array<float, N> market_values{};

    // Compute the initial values of the assets
    for (size_t i = 0; i < N; ++i) {
        current_values[i] = scenario.initial_value * (scenario.portfolio[i].allocation_ / 100.0f);
        market_values[i]  = scenario.initial_value * (scenario.portfolio[i].allocation_ / 100.0f);
        returns[i]        = start_returns[i]++;
        exchanges[i]      = start_exchanges[i]++;
    }

    auto inflation = start_inflation++;
    decltype(inflation) cape;

    if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
        cape = start_cape++;
    }

    // The money that is still locked, it has the same returns and the same fees as the portfolio
    auto locked = scenario.locked;

    float total_withdrawn = 0.0f;
    bool  failure         = false;

    auto step = [&](auto result) {
        if (!failure && !result()) {
            failure = true;
            res.record_failure(context.months, current_month, current_year);
        }
    };

    for (size_t y = current_year; y <= end_year; ++y) {
        context.year_start_value = current_value(current_values);
        context.year_withdrawn   = 0.0f;

        size_t m = 0;
        for (m = (y == current_year ? current_month : 1); !failure && m <= (y == end_year ? end_month : 12); ++m, ++context.months) {
            // Invest the money that is now accessible
            std::erase_if(locked, [&](const auto& money) {
                if (context.months <= money.months) {
                    return false;
                }

                for (size_t i = 0; i < N; ++i) {
                    current_values[i] += money.amount * (scenario.portfolio[i].allocation_ / 100.0f);
                }

                return true;
            });

            const auto value_before_returns = current_value(current_values);

            // Adjust the portfolio with the returns and exchanges
            for (size_t i = 0; i < N; ++i) {
                current_values[i] *= returns[i]->value;
                current_values[i] *= exchanges[i]->value;

                market_values[i] *= returns[i]->value;
                market_values[i] *= exchanges[i]->value;

                ++returns[i];
                ++exchanges[i];
            }

            // Stock market losses can cause failure
            step([&]() { return !scenario.is_failure(context, current_value(current_values)); });

            // Glidepath
            step([&]() { return glidepath(scenario, context, current_values); });

            // Monthly Rebalance
            step([&]() { return monthly_rebalance(scenario, context, current_values); });

            // Simulate TER
            step([&]() { return pay_fees(scenario, context, current_values); });

            // The portfolio is not empty here, unless this is already a failure
            if (!failure) {
                for (auto& money : locked) {
                    money.amount *= current_value(current_values) / value_before_returns;
                }
            }

            // Adjust everything for inflation
            context.withdrawal *= inflation->value;
            context.dwz_ceiling *= inflation->value;
            context.dwz_floor *= inflation->value;
            context.minimum *= inflation->value;
            context.target_value_ *= inflation->value;
            context.price_index *= inflation->value;
            ++inflation;

            if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
                ++cape;
            }

            const auto value_before_withdrawal = current_value(current_values);

            // Monthly withdrawal
            step([&]() { return withdraw(scenario, context, current_values, market_values, cape); });

            if (!scenario.light_mode) {
                const bool new_year = (context.months - 1) % 12 == 0;
                res.spending_nominal.record(context.last_withdrawal_amount, new_year);
                res.spending_real.record(context.last_withdrawal_amount / context.price_index, new_year);
                res.spending_rel.record(context.last_withdrawal_amount / value_before_withdrawal, new_year);
            }
        }

        total_withdrawn += context.year_withdrawn;

        // Yearly Rebalance and check for failure
        step([&]() { return yearly_rebalance(scenario, context, current_values); });

        // Record effective withdrawal rates

        if (failure && !scenario.light_mode) {
            auto eff_wr = context.year_withdrawn / context.year_start_value;

            if (!res.lowest_eff_wr_year || eff_wr < res.lowest_eff_wr) {
                res.lowest_eff_wr_start_year  = current_year;
                res.lowest_eff_wr_start_month = current_month;
                res.lowest_eff_wr_year        = y;
                res.lowest_eff_wr             = eff_wr;
            }

            if (!res.highest_eff_wr_year || eff_wr > res.highest_eff_wr) {
                res.highest_eff_wr_start_year  = current_year;
                res.highest_eff_wr_start_month = current_month;
                res.highest_eff_wr_year        = y;
                res.highest_eff_wr             = eff_wr;
            }

            break;
        }
    }

    const auto final_value = failure ? 0.0f : current_value(current_values);

    if (!failure) {
        ++res.successes;

        if (context.flexible) {
            ++res.flexible_successes;
        }

        // Total amount of money withdrawn
        res.total_withdrawn += total_withdrawn;
    } else {
        ++res.failures;

        if (context.flexible) {
            ++res.flexible_failures;
        }
    }

    if (!scenario.light_mode) {
        res.tv.record(final_value, current_month, current_year);
        res.tv_real.record(final_value / context.price_index, current_month, current_year);
        res.flexible.push_back(context.flexible ? 1.0f : 0.0f);

        if (failure) {
            res.spending_nominal.values.pop_back();
            res.spending_real.values.pop_back();
            res.spending_rel.values.pop_back();
        }
    }
}

template <size_t N>
swr::results swr_simulation_inside(swr::results& res, swr::scenario& scenario, size_t withdraw_index, rate_search* search) {
    auto start_tp = chr::high_resolution_clock::now();

    auto& inflation_data = scenario.inflation_data;
    auto& values         = scenario.values;
    auto& exchange_rates = scenario.exchange_rates;

    // Prepare the starting points (for efficiency)
    data_vector_array<N> start_returns;
    data_vector_array<N> start_exchanges;

    for (size_t i = 0; i < N; ++i) {
        start_returns[i]   = swr::get_start(values[i], scenario.start_year, 1);
        start_exchanges[i] = swr::get_start(exchange_rates[i], scenario.start_year, 1);
    }

    auto start_inflation = swr::get_start(inflation_data, scenario.start_year, 1);

    decltype(start_inflation) start_cape;
    if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
        start_cape = swr::get_start(scenario.cape, scenario.start_year, 1);
    }

    // 3. Do the actual simulation

    if (scenario.simulation == swr::Simulation::BACKTESTING) {
        for (size_t current_year = scenario.start_year; current_year <= scenario.end_year - scenario.years; ++current_year) {
            for (size_t current_month = 1; current_month <= 12; ++current_month) {
                if (search) {
                    search_period<N>(*search, res, scenario, withdraw_index, current_year, current_month, start_returns, start_exchanges, start_inflation, start_cape);
                } else {
                    swr_simulation_period<N>(res, scenario, withdraw_index, current_year, current_month, start_returns, start_exchanges, start_inflation, start_cape);
                }

                // After each starting point, we check if we should timeout

                if (scenario.timeout_msecs) {
                    auto stop_tp  = chr::high_resolution_clock::now();
                    auto duration = chr::duration_cast<chr::milliseconds>(stop_tp - start_tp).count();

                    if (std::cmp_greater(duration, scenario.timeout_msecs)) {
                        res.message = "The computation took too long";
                        res.error   = true;
                        std::cout << "ERROR: Timeout after " << duration << "ms\n";
                        return res;
                    }
                }

                // Go to the next round of data

                for (size_t i = 0; i < N; ++i) {
                    ++start_returns[i];
                    ++start_exchanges[i];
                }

                ++start_inflation;
                ++start_cape;
            }
        }
    } else if (scenario.simulation == swr::Simulation::BOOTSTRAPPING) {
        std::random_device                    rd;
        std::default_random_engine            g(rd());
        std::uniform_int_distribution<size_t> dist(scenario.start_year, scenario.end_year);

        auto overwrite_year = [](auto left, auto right) {
            for (size_t i = 0; i < 12; ++i) {
                right->value = left->value;
                ++left;
                ++right;
            }
        };

        // Create copies of all data
        auto copy_inflation_data = scenario.inflation_data;
        auto copy_values         = scenario.values;
        auto copy_exchange_rates = scenario.exchange_rates;

        data_vector_array<N> copy_start_returns;
        data_vector_array<N> copy_start_exchanges;

        // Get an iterator to the data of the copy

        for (size_t i = 0; i < N; ++i) {
            copy_start_returns[i]   = copy_values[i].begin();
            copy_start_exchanges[i] = copy_exchange_rates[i].begin();
        }

        const auto copy_start_inflation = copy_inflation_data.begin();
        const auto copy_start_cape = copy_start_inflation; // TODO Support CAPE with BOOTSTRAPPING

        for (size_t simulation = 0; simulation < scenario.simulations; ++simulation) {
            for (size_t year = 0; year < scenario.years; ++year) {
                const size_t replacement_year = dist(g);

                for (size_t i = 0; i < N; ++i) {
                    auto replacement_returns = swr::get_start_hint(start_returns[i], scenario.values[i], replacement_year, 1);
                    overwrite_year(replacement_returns, copy_start_returns[i] + year * 12);

                    auto replacement_exchanges = swr::get_start_hint(start_exchanges[i], scenario.exchange_rates[i], replacement_year, 1);
                    overwrite_year(replacement_exchanges, copy_start_exchanges[i] + year * 12);
                }

                auto replacement_inflation = swr::get_start_hint(start_inflation, scenario.inflation_data, replacement_year, 1);
                overwrite_year(replacement_inflation, copy_start_inflation + year * 12);
            }

            if (search) {
                search_period<N>(*search, res, scenario, withdraw_index, scenario.start_year, 1, copy_start_returns, copy_start_exchanges, copy_start_inflation, copy_start_cape);
            } else {
                swr_simulation_period<N>(res, scenario, withdraw_index, scenario.start_year, 1, copy_start_returns, copy_start_exchanges, copy_start_inflation, copy_start_cape);
            }
        }
    } else if (scenario.simulation == swr::Simulation::MONTE_CARLO) {
        auto mean_data = [&scenario](const auto& data) {
            float mean = 0.0f;
            size_t count = 0;
            for (auto x : data) {
                if (x.year >= scenario.start_year && x.year <= scenario.end_year) {
                    mean += std::log(x.value);
                    ++count;
                }
            }
            return mean / count;
        };

        auto stddev_data = [&scenario](const auto& data, float mean) {
            float std = 0.0f;
            size_t count = 0;
            for (auto x : data) {
                if (x.year >= scenario.start_year && x.year <= scenario.end_year) {
                    std += (std::log(x.value) - mean) * (std::log(x.value) - mean);
                    ++count;
                }
            }
            return std::sqrt(std / count);
        };

        auto mean_inflation = mean_data(scenario.inflation_data);
        auto stdd_inflation = stddev_data(scenario.inflation_data, mean_inflation);

        std::array<float, N> mean_returns{};
        std::array<float, N> stdd_returns{};

        std::array<float, N> mean_exchange_rates{};
        std::array<float, N> stdd_exchange_rates{};

        for (size_t i = 0; i < N; ++i) {
            mean_returns[i] = mean_data(scenario.values[i]);
            stdd_returns[i] = stddev_data(scenario.values[i], mean_returns[i]);

            mean_exchange_rates[i] = mean_data(scenario.exchange_rates[i]);
            stdd_exchange_rates[i] = stddev_data(scenario.exchange_rates[i], mean_exchange_rates[i]);
        }

        std::random_device         rd;
        std::default_random_engine g(rd());

        std::normal_distribution<float> dist_inflation(mean_inflation, stdd_inflation);

        std::array<std::normal_distribution<float>, N> dist_returns{};

        // There is a single currency pair, so all the assets share the same draw
        std::normal_distribution<float> dist_exchange(0.0f, 1.0f);

        for (size_t i = 0; i < N; ++i) {
            dist_returns[i] = std::normal_distribution<float>(mean_returns[i], stdd_returns[i]);
        }

        // Create copies of all data
        auto copy_inflation_data = scenario.inflation_data;
        auto copy_values         = scenario.values;
        auto copy_exchange_rates = scenario.exchange_rates;

        data_vector_array<N> copy_start_returns;
        data_vector_array<N> copy_start_exchanges;

        // Get an iterator to the data of the copy

        for (size_t i = 0; i < N; ++i) {
            copy_start_returns[i]   = copy_values[i].begin();
            copy_start_exchanges[i] = copy_exchange_rates[i].begin();
        }

        const auto copy_start_inflation = copy_inflation_data.begin();
        const auto copy_start_cape = copy_start_inflation; // TODO Support CAPE with MONTE_CARLO

        for (size_t simulation = 0; simulation < scenario.simulations; ++simulation) {
            for (size_t month = 0; month < scenario.years * 12; ++month) {
                const float log_inflation        = dist_inflation(g);
                copy_inflation_data[month].value = std::exp(log_inflation);

                const float exchange_draw = dist_exchange(g);

                for (size_t i = 0; i < N; ++i) {
                    const float log_returns     = dist_returns[i](g);
                    copy_values[i][month].value = std::exp(log_returns);

                    if (scenario.exchange_set[i]) {
                        const float log_exchange_rates      = mean_exchange_rates[i] + stdd_exchange_rates[i] * exchange_draw;
                        copy_exchange_rates[i][month].value = std::exp(log_exchange_rates);
                    }
                }
            }

            if (search) {
                search_period<N>(*search, res, scenario, withdraw_index, scenario.start_year, 1, copy_start_returns, copy_start_exchanges, copy_start_inflation, copy_start_cape);
            } else {
                swr_simulation_period<N>(res, scenario, withdraw_index, scenario.start_year, 1, copy_start_returns, copy_start_exchanges, copy_start_inflation, copy_start_cape);
            }
        }
    } else {
        res.error   = true;
        res.message = "Invalid simulation method";
        return res;
    }

    res.withdrawn_per_year = (res.total_withdrawn / scenario.years) / static_cast<float>(res.successes);

    res.highest_eff_wr *= 100.0f;
    res.lowest_eff_wr *= 100.0f;

    res.success_rate = 100 * (res.successes / static_cast<float>(res.successes + res.failures));
    res.tv.compute();
    res.tv_real.compute();

    res.spending_nominal.compute(scenario.years);
    res.spending_real.compute(scenario.years);
    res.spending_rel.compute(scenario.years);

    simulations += res.tv.values.size();

    return res;
}

template <size_t N>
swr::results swr_simulation(swr::scenario& scenario, rate_search * search) {
    auto& inflation_data = scenario.inflation_data;
    auto& values         = scenario.values;
    auto& exchange_rates = scenario.exchange_rates;

    // The final results
    swr::results res;

    if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
        if (scenario.simulation != swr::Simulation::BACKTESTING) {
            res.message = "CAPE currently only works with BACKTESTING";
            res.error   = true;
            return res;
        }

        scenario.cape = swr::load_value_direct("cape");

        if (scenario.cape.empty()) {
            res.message = "No CAPE data available";
            res.error   = true;
            return res;
        }
    }

    // For compatibility, we set up exchange_rates and exchange_sets

    if (scenario.exchange_set.empty() || exchange_rates.empty()) {
        res.message = "Invalid scenario (no exchange rates)";
        res.error   = true;
        return res;
    }

    // 0. Make sure the years make some sense

    if (scenario.start_year >= scenario.end_year) {
        res.message = "The end year must be higher than the start year";
        res.error   = true;
        return res;
    }

    if (!scenario.years) {
        res.message = "The number of years must be at least 1";
        res.error   = true;
        return res;
    }

    // 1. Adapt the start and end year with inflation and stocks
    // Note: the data is already normalized so we do not have to check for stat
    // and end months

    bool changed = false;

    // A. If the interval is totally out, there is nothing we can do

    if (scenario.strict_validation) {
        if (!valid_year(inflation_data, scenario.start_year) && !valid_year(inflation_data, scenario.end_year)) {
            res.message = "The given period is out of the historical data, it's either too far in the future or too far in the past";
            res.error   = true;
            return res;
        }

        for (auto& v : values) {
            if (!valid_year(v, scenario.start_year) && !valid_year(v, scenario.end_year)) {
                res.message = "The given period is out of the historical data, it's either too far in the future or too far in the past";
                res.error   = true;
                return res;
            }
        }
    }

    // B. Try to adapt the years

    if (inflation_data.front().year > scenario.start_year) {
        scenario.start_year = inflation_data.front().year;
        changed             = true;
    }

    if (inflation_data.back().year < scenario.end_year) {
        scenario.end_year = inflation_data.back().year;
        changed           = true;
    }

    for (auto& v : values) {
        if (v.front().year > scenario.start_year) {
            scenario.start_year = v.front().year;
            changed             = true;
        }

        if (v.back().year < scenario.end_year) {
            scenario.end_year = v.back().year;
            changed           = true;
        }
    }

    for (size_t i = 0; i < N; ++i) {
        if (scenario.exchange_set[i]) {
            auto& v = exchange_rates[i];

            if (v.front().year > scenario.start_year) {
                scenario.start_year = v.front().year;
                changed             = true;
            }

            if (v.back().year < scenario.end_year) {
                scenario.end_year = v.back().year;
                changed           = true;
            }
        }
    }

    if (scenario.wmethod == swr::WithdrawalMethod::CAPE) {
        if (scenario.cape.front().year > scenario.start_year) {
            scenario.start_year = scenario.cape.front().year;
            changed             = true;
        }

        if (scenario.cape.back().year < scenario.end_year) {
            scenario.end_year = scenario.cape.back().year;
            changed           = true;
        }
    }

    if (changed) {
        // It's possible that the change is invalid
        if (scenario.end_year <= scenario.start_year) {
            res.message = "The period is invalid with this duration. Try to use a longer period (1871-2018 works well) or a shorter duration.";
            res.error   = true;
            return res;
        }

        std::stringstream ss;
        ss << "The period has been changed to " << scenario.start_year << ":" << scenario.end_year << " based on the available data. ";
        res.message = ss.str();
    }

    // 2. Make sure the simulation makes sense

    if (scenario.portfolio.empty()) {
        res.message = "Cannot work with an empty portfolio";
        res.error   = true;
        return res;
    }

    if (scenario.wmethod == swr::WithdrawalMethod::VANGUARD && scenario.withdraw_frequency != 1) {
        res.message = "Vanguard dynamic spending is only implemented with monthly withdrawals";
        res.error   = true;
        return res;
    }

    if (scenario.wmethod == swr::WithdrawalMethod::DIE_WITH_ZERO && scenario.withdraw_frequency != 1) {
        res.message = "Die with zero is only implemented with monthly withdrawals";
        res.error   = true;
        return res;
    }

    if (scenario.wmethod == swr::WithdrawalMethod::VPW && scenario.withdraw_frequency != 1) {
        res.message = "VPW is only implemented with monthly withdrawals";
        res.error   = true;
        return res;
    }

    size_t withdraw_index = 0;
    if (scenario.wselection != swr::WithdrawalSelection::ALLOCATION) {
        auto& portfolio = scenario.portfolio;

        if (portfolio.size() != 2) {
            res.message = "This withdrawal selection method only works with two assets";
            res.error   = true;
            return res;
        }

        if (portfolio[0].asset != "us_stocks" && portfolio[0].asset != "us_bonds") {
            res.message = "This withdrawal selection method only works with bonds and stocks";
            res.error   = true;
            return res;
        }

        if (portfolio[1].asset != "us_stocks" && portfolio[1].asset != "us_bonds") {
            res.message = "This withdrawal selection method only works with bonds and stocks";
            res.error   = true;
            return res;
        }

        if (scenario.wselection == swr::WithdrawalSelection::BONDS) {
            withdraw_index = portfolio[0].asset == "us_bonds" ? 0 : 1;
        } else if (scenario.wselection == swr::WithdrawalSelection::STOCKS) {
            withdraw_index = portfolio[0].asset == "us_stocks" ? 0 : 1;
        }
    }

    if (scenario.end_year - scenario.start_year < scenario.years) {
        std::stringstream ss;
        ss << "The period is too short for a " << scenario.years << " years simulation. "
           << "The number of years has been reduced to " << (scenario.end_year - scenario.start_year);
        res.message += ss.str();

        scenario.years = scenario.end_year - scenario.start_year;
    }

    if (scenario.glidepath) {
        auto& portfolio = scenario.portfolio;
        if (portfolio[0].asset != "us_stocks") {
            res.message = "The first assert must be us_stocks for glidepath";
            res.error   = true;
            return res;
        }

        if (scenario.rebalance != swr::Rebalancing::NONE && scenario.rebalance != swr::Rebalancing::MONTHLY) {
            res.message = "Invalid rebalancing method for glidepath";
            res.error   = true;
            return res;
        }

        if (scenario.gp_pass == 0.0f) {
            res.message = std::format("Invalid pass ({}) for glidepath", scenario.gp_pass);
            res.error   = true;
            return res;
        }

        if (scenario.gp_pass > 0.0f && scenario.gp_goal <= portfolio[0].allocation) {
            res.message = std::format("Invalid goal/pass ({}/{}) (1) for glidepath", scenario.gp_goal, scenario.gp_pass);
            res.error   = true;
            return res;
        }

        if (scenario.gp_pass < 0.0f && scenario.gp_goal >= portfolio[0].allocation) {
            res.message = std::format("Invalid goal/pass ({}/{}) (2) for glidepath", scenario.gp_goal, scenario.gp_pass);
            res.error   = true;
            return res;
        }
    }

    if (scenario.flexibility != swr::Flexibility::NONE) {
        if (scenario.wmethod != swr::WithdrawalMethod::STANDARD) {
            res.message = "Invalid withdrawal method for flexibility";
            res.error   = true;
            return res;
        }

        if (scenario.initial_cash > 0.0f) {
            res.message = "Cannot use cash with flexibility";
            res.error   = true;
            return res;
        }

        if (scenario.flexibility_threshold_1 <= scenario.flexibility_threshold_2) {
            res.message = "The first threshold must be higher than the second";
            res.error   = true;
            return res;
        }
    }

    // More validation of data (should not happen but would fail silently otherwise)

    bool valid = true;
    for (size_t i = 0; i < N; ++i) {
        valid &= swr::is_start_valid(values[i], scenario.start_year, 1);
        valid &= swr::is_start_valid(exchange_rates[i], scenario.start_year, 1);
    }

    valid &= swr::is_start_valid(inflation_data, scenario.start_year, 1);

    if (!valid) {
        res.message = "Invalid data points (internal bug, contact the developer)";
        res.error   = true;
        return res;
    }

    return swr_simulation_inside<N>(res, scenario, withdraw_index, search);
}
// Find the highest successful rate for one starting month
template <size_t N, typename... Args>
void search_period(rate_search& search, swr::results& res, swr::scenario& scenario, Args... args) {
    const auto n = search.rates.size();

    // All the rates before lo are successful and all the rates from hi are failures
    size_t lo   = 0;
    size_t hi   = n;
    size_t step = 1;

    while (lo < hi) {
        size_t mid = 0;

        if (lo > 0 && hi < n) {
            // There is a success and a failure, search between them
            mid = (lo + hi) / 2;
        } else if (lo > 0) {
            // Only successes so far, move up faster and faster
            mid = std::min(lo + step - 1, hi - 1);
            step *= 2;
        } else if (hi < n) {
            // Only failures so far, move down faster and faster
            mid = hi - std::min(step, hi);
            step *= 2;
        } else {
            // Consecutive starting months generally have very close results
            mid = std::min(search.previous, n - 1);
        }

        scenario.wr       = search.rates[mid];
        const auto before = res.successes;
        swr_simulation_period<N>(res, scenario, args...);

        if (res.successes > before) {
            lo = mid + 1; // Success, try a higher rate
        } else {
            hi = mid; // Failure, try a lower rate
        }
    }

    // All the rates below lo are successful
    for (size_t i = 0; i < lo; ++i) {
        ++search.successes[i];
    }

    search.previous = lo;
    ++search.periods;
}

swr::results run_simulation(swr::scenario& scenario, rate_search* search) {
    const size_t number_of_assets = scenario.portfolio.size();

    switch (number_of_assets) {
    case 1:
        return swr_simulation<1>(scenario, search);
    case 2:
        return swr_simulation<2>(scenario, search);
    case 3:
        return swr_simulation<3>(scenario, search);
    case 4:
        return swr_simulation<4>(scenario, search);
    case 5:
        return swr_simulation<5>(scenario, search);
    case 6:
        return swr_simulation<6>(scenario, search);
    case 7:
        return swr_simulation<7>(scenario, search);
    case 8:
        return swr_simulation<8>(scenario, search);
    default:
        swr::results res;
        res.message = "The number of assets is too high";
        res.error   = true;
        return res;
    }
}


} // end of anonymous namespace

swr::Rebalancing swr::parse_rebalance(const std::string& str) {
    if (str == "none") {
        return Rebalancing::NONE;
    }
    if (str == "monthly") {
        return Rebalancing::MONTHLY;
    }
    if (str == "yearly") {
        return Rebalancing::YEARLY;
    }
    return Rebalancing::THRESHOLD;
}

std::ostream& swr::operator<<(std::ostream& out, const Rebalancing& rebalance) {
    switch (rebalance) {
    case Rebalancing::NONE:
        return out << "none";
    case Rebalancing::MONTHLY:
        return out << "monthly";
    case Rebalancing::YEARLY:
        return out << "yearly";
    case Rebalancing::THRESHOLD:
        return out << "threshold";
    }

    return out << "Unknown rebalancing";
}

std::ostream& swr::operator<<(std::ostream& out, const WithdrawalMethod& wmethod) {
    switch (wmethod) {
    case WithdrawalMethod::STANDARD:
        return out << "standard";
    case WithdrawalMethod::CURRENT:
        return out << "current";
    case WithdrawalMethod::CAPE:
        return out << "cape";
    case WithdrawalMethod::VANGUARD:
        return out << "vanguard";
    case WithdrawalMethod::DIE_WITH_ZERO:
        return out << "die_with_zero";
    case WithdrawalMethod::VPW:
        return out << "VPW";
    }

    return out << "Unknown withdrawal method";
}

std::ostream& swr::operator<<(std::ostream& out, const WithdrawalSelection& wselection) {
    switch (wselection) {
    case swr::WithdrawalSelection::ALLOCATION:
        return out << "allocatio";
    case swr::WithdrawalSelection::STOCKS:
        return out << "stocks";
    case swr::WithdrawalSelection::BONDS:
        return out << "bonds";
    }

    return out << "Unknown withdrawal method";
}

swr::graph_results swr::success_rates(scenario scenario, const std::vector<float>& rates) {
    rate_search search{rates, std::vector<size_t>(rates.size())};

    auto res = run_simulation(scenario, &search);

    graph_results graph;
    graph.message = res.message;
    graph.error   = res.error;

    if (!res.error) {
        for (auto count : search.successes) {
            graph.success_rates.push_back(100.0f * count / search.periods);
        }
    }

    return graph;
}

swr::results swr::simulation(scenario& scenario) {
    return run_simulation(scenario, nullptr);
}

void swr::spending_stats::compute(size_t years) {
    if (values.empty()) {
        median  = 0;
        minimum = 0;
        maximum = 0;
        average = 0;
        return;
    }

    std::vector<float> spending;

    for (auto& yearly : values) {
        spending.push_back(std::accumulate(yearly.begin(), yearly.end(), 0.0f));

        for (size_t y = 1; y < yearly.size(); ++y) {
            ++years_compared;

            if (yearly[y] >= 1.5f * yearly[0]) {
                ++years_large;
            }

            if (yearly[y] <= 0.5f * yearly[0]) {
                ++years_small;
            }

            if (yearly[y] >= 1.1f * yearly[y - 1]) {
                ++years_volatile_up;
            }

            if (yearly[y] <= 0.9f * yearly[y - 1]) {
                ++years_volatile_down;
            }
        }
    }

    std::ranges::sort(spending);

    median  = spending[spending.size() / 2] / years;
    minimum = spending.front() / years;
    maximum = spending.back() / years;
    average = (std::accumulate(spending.begin(), spending.end(), 0.0f) / spending.size()) / years;
}

size_t swr::simulations_ran() {
    return simulations;
}

std::ostream& swr::operator<<(std::ostream& out, const scenario& scenario) {
    out << "{"
        << "portfolio=" << scenario.portfolio << " inflation=" << scenario.inflation_data.name
        << " exchange_set=" << std::ranges::count(scenario.exchange_set, true) << " wr=" << scenario.wr << " rebalance={" << scenario.rebalance << ","
        << scenario.threshold << "}"
        << " init=" << scenario.initial_value << " years={" << scenario.years << "," << scenario.start_year << "," << scenario.end_year << "}"
        << " withdraw={" << scenario.withdraw_frequency << "," << scenario.wmethod << "," << scenario.wselection << "," << scenario.minimum << "}"
        << " fees=" << scenario.fees << " soc_sec={" << scenario.social_security << "," << scenario.social_delay << "," << scenario.social_coverage << ','
        << scenario.social_amount << "}"
        << " pensions=" << scenario.pensions.size() << " locked=" << scenario.locked.size() << " extra_income={" << scenario.extra_income << ","
        << scenario.extra_income_amount << "}"
        << " gp={" << scenario.glidepath << "," << scenario.gp_pass << " " << scenario.gp_goal << "}"
        << " fin={" << scenario.final_inflation << "," << scenario.final_threshold << "}"
        << " cash={" << scenario.cash_simple << "," << scenario.initial_cash << "}"
        << "}";
    return out;
}
