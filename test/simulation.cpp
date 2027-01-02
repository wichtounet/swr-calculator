//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <cmath>
#include <numeric>
#include <sstream>

#include "doctest.h"

#include "simulation.hpp"

// The simulations use artificial data, so that the expected results can be computed by hand

namespace {

constexpr size_t first_year = 2000;
constexpr size_t last_year  = 2020;

swr::data_vector constant(float value) {
    swr::data_vector data;
    for (size_t year = first_year; year <= last_year; ++year) {
        for (size_t month = 1; month <= 12; ++month) {
            data.data.push_back({month, year, value});
        }
    }
    return data;
}

// Alternate between two values
swr::data_vector alternate(float first, float second) {
    auto data = constant(first);
    for (size_t i = 1; i < data.size(); i += 2) {
        data[i].value = second;
    }
    return data;
}

// Each asset has the same return every month. By default, there are no fees, no inflation and no exchange rates.
// 4% of 1000 for five years means 200 of withdrawals.
swr::scenario make_scenario(const std::string& portfolio, const std::vector<float>& returns) {
    swr::scenario scenario;
    scenario.portfolio      = swr::parse_portfolio(portfolio, false);
    scenario.inflation_data = constant(1.0f);
    scenario.years          = 5;
    scenario.wr             = 4.0f;
    scenario.start_year     = first_year;
    scenario.end_year       = last_year;
    scenario.fees           = 0.0f;

    for (const float value : returns) {
        scenario.values.push_back(constant(value));
        scenario.exchange_rates.push_back(constant(1.0f));
        scenario.exchange_set.push_back(false);
    }

    return scenario;
}

swr::scenario single(float returns = 1.0f) {
    return make_scenario("us_stocks:100;", {returns});
}

swr::scenario stocks_bonds(float stocks = 1.0f, float bonds = 1.0f) {
    return make_scenario("us_stocks:50;us_bonds:50;", {stocks, bonds});
}

doctest::Approx approx(double value) {
    return doctest::Approx(value).epsilon(0.0005);
}

// Run a simulation where everything is constant and return the terminal value of the first period
float first_terminal_value(swr::scenario scenario) {
    const auto res = swr::simulation(scenario);
    REQUIRE_MESSAGE(!res.error, res.message);
    REQUIRE_FALSE(res.tv.values.empty());
    return res.tv.values[0];
}

std::string error_message(swr::scenario scenario) {
    const auto res = swr::simulation(scenario);
    CHECK(res.error);
    return res.message;
}

// The normal distributions of Monte Carlo need a standard deviation higher than zero
void add_tiny_volatility(swr::scenario& scenario) {
    auto apply = [](swr::data_vector& data) {
        for (size_t i = 0; i < data.size(); ++i) {
            data[i].value *= i % 2 ? 1.00001f : 0.99999f;
        }
    };

    apply(scenario.inflation_data);
    for (size_t i = 0; i < scenario.values.size(); ++i) {
        apply(scenario.values[i]);
        apply(scenario.exchange_rates[i]);
    }
}

float stddev_log(const std::vector<float>& values) {
    double mean = 0.0;
    for (const float v : values) {
        mean += std::log(v) / values.size();
    }

    double variance = 0.0;
    for (const float v : values) {
        variance += (std::log(v) - mean) * (std::log(v) - mean) / values.size();
    }

    return std::sqrt(variance);
}

} // namespace

// Base simulation

TEST_CASE("simulation/withdrawals") {
    auto scenario = single();
    auto res      = swr::simulation(scenario);

    REQUIRE_FALSE(res.error);
    CHECK(res.message.empty());

    // One simulation for each starting month from 2000 to 2015
    CHECK(res.successes == 16 * 12);
    CHECK(res.failures == 0);
    CHECK(res.success_rate == 100.0f);
    CHECK(res.tv.values.size() == 16 * 12);

    CHECK(res.tv.worst == approx(800));
    CHECK(res.tv.median == approx(800));
    CHECK(res.tv.best == approx(800));
    CHECK(res.tv.average == approx(800));
    CHECK(res.spending_nominal.average == approx(40));
    CHECK(res.withdrawn_per_year == approx(40));
}

TEST_CASE("simulation/real_spending") {
    auto scenario           = single();
    scenario.inflation_data = constant(1.01f);

    // The withdrawals follow the inflation, so the real spending is the same every year
    {
        const auto res = swr::simulation(scenario);
        REQUIRE_MESSAGE(!res.error, res.message);
        REQUIRE(res.spending_real.values.size() == res.successes);
        REQUIRE(res.spending_real.values.at(0).size() == 5);
        REQUIRE(res.spending_nominal.values.at(0).size() == 5);

        double index = 1.0;
        for (size_t year = 0; year < 5; ++year) {
            CAPTURE(year);

            double nominal = 0.0;
            for (size_t month = 0; month < 12; ++month) {
                index *= 1.01;
                nominal += index * 40.0 / 12.0;
            }

            CHECK(res.spending_nominal.values[0][year] == approx(nominal));
            CHECK(res.spending_real.values[0][year] == approx(40));
        }

        CHECK(res.spending_real.average == approx(40));
        CHECK(res.spending_real.median == approx(40));
        CHECK(res.spending_real.minimum == approx(40));
        CHECK(res.spending_real.maximum == approx(40));

        // The nominal spending increases by 12.7% per year
        CHECK(res.spending_nominal.percentage(res.spending_nominal.years_volatile_up) == approx(100));
        CHECK(res.spending_real.percentage(res.spending_real.years_volatile_up) == 0.0f);
    }

    // Without inflation, both are the same
    {
        scenario.inflation_data = constant(1.0f);
        scenario.wmethod        = swr::WithdrawalMethod::CURRENT;

        const auto res = swr::simulation(scenario);
        REQUIRE_MESSAGE(!res.error, res.message);
        CHECK(res.spending_real.values == res.spending_nominal.values);
    }
}

TEST_CASE("simulation/failure") {
    // 22.5 per month, there is not enough money in the 45th month
    auto scenario = single();
    scenario.wr   = 27.0f;

    auto res = swr::simulation(scenario);

    REQUIRE_FALSE(res.error);
    CHECK(res.successes == 0);
    CHECK(res.failures == 16 * 12);
    CHECK(res.success_rate == 0.0f);
    CHECK(res.worst_duration == 45);
    CHECK(res.worst_starting_year == first_year);
    CHECK(res.worst_starting_month == 1);
    CHECK(res.tv.best == 0.0f);
}

TEST_CASE("simulation/partial_success") {
    // The first month of 2010 loses almost everything
    auto scenario = single();
    swr::get_start(scenario.values[0], 2010, 1)->value = 0.001f;

    auto res = swr::simulation(scenario);

    // The periods of 60 months that contain this month are failures
    REQUIRE_FALSE(res.error);
    CHECK(res.failures == 60);
    CHECK(res.successes == 16 * 12 - 60);
    CHECK(res.success_rate == approx(100.0 * 132 / 192));
}

TEST_CASE("simulation/returns") {
    auto scenario = single(1.01f);
    scenario.wr   = 0.0f;
    CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(1.01, 60)));
}

TEST_CASE("simulation/fees") {
    auto scenario = single();
    scenario.wr   = 0.0f;
    scenario.fees = 0.012f;
    CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(0.999, 60)));
}

TEST_CASE("simulation/exchange_rates") {
    auto scenario              = single(1.01f);
    scenario.wr                = 0.0f;
    scenario.exchange_set[0]   = true;
    scenario.exchange_rates[0] = constant(0.995f);
    CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(1.01 * 0.995, 60)));
}

TEST_CASE("simulation/inflation") {
    auto scenario           = single();
    scenario.inflation_data = constant(1.01f);

    double expected = 1000.0;
    for (size_t month = 1; month <= 60; ++month) {
        expected -= 40.0 / 12.0 * std::pow(1.01, month);
    }

    CHECK(first_terminal_value(scenario) == approx(expected));
}

TEST_CASE("simulation/withdraw_frequency") {
    // 36 months do not divide the 60 months of the simulation, the last withdrawal must be smaller
    for (const size_t frequency : {1, 3, 12, 36, 60}) {
        CAPTURE(frequency);

        auto scenario               = single();
        scenario.withdraw_frequency = frequency;
        CHECK(first_terminal_value(scenario) == approx(800));
    }
}

TEST_CASE("simulation/final_threshold") {
    auto scenario            = single();
    scenario.final_threshold = 0.7f;
    CHECK(swr::simulation(scenario).success_rate == 100.0f);

    scenario.final_threshold = 0.9f;
    CHECK(swr::simulation(scenario).success_rate == 0.0f);
}

TEST_CASE("simulation/final_inflation") {
    // Money grows as fast as inflation, but nothing is left above the real value after the withdrawals
    auto scenario            = single(1.01f);
    scenario.inflation_data  = constant(1.01f);
    scenario.final_threshold = 1.0f;

    scenario.final_inflation = true;
    CHECK(swr::simulation(scenario).success_rate == 0.0f);

    scenario.final_inflation = false;
    CHECK(swr::simulation(scenario).success_rate == 100.0f);
}

// Rebalancing

TEST_CASE("simulation/rebalance") {
    auto scenario = stocks_bonds(1.02f, 1.0f);
    scenario.wr   = 0.0f;

    SUBCASE("none") {
        CHECK(first_terminal_value(scenario) == approx(500 + 500 * std::pow(1.02, 60)));
    }

    SUBCASE("monthly") {
        scenario.rebalance = swr::Rebalancing::MONTHLY;
        CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(1.01 * (1 - 0.00005), 60)));
    }

    SUBCASE("yearly") {
        scenario.rebalance = swr::Rebalancing::YEARLY;
        const double year  = (1 + std::pow(1.02, 12)) / 2;
        CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(year * (1 - 0.0001), 5)));
    }

    SUBCASE("threshold/always") {
        scenario.rebalance = swr::Rebalancing::THRESHOLD;
        scenario.threshold = 0.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(1.01 * (1 - 0.0001), 60)));
    }

    SUBCASE("threshold/never") {
        scenario.rebalance = swr::Rebalancing::THRESHOLD;
        scenario.threshold = 1.0f;
        CHECK(first_terminal_value(scenario) == approx(500 + 500 * std::pow(1.02, 60)));
    }
}

TEST_CASE("simulation/glidepath") {
    // From 50% to 60% of stocks in ten months. Only the first two months have returns.
    auto scenario      = stocks_bonds();
    scenario.wr        = 0.0f;
    scenario.rebalance = swr::Rebalancing::MONTHLY;
    scenario.glidepath = true;
    scenario.gp_pass   = 1.0f;
    scenario.gp_goal   = 60.0f;

    scenario.values[0][0].value = 1.1f;
    scenario.values[0][1].value = 1.1f;

    CHECK(first_terminal_value(scenario) == approx(1000 * 1.05 * 1.051 * std::pow(1 - 0.00005, 60)));
}

// Withdrawal methods

TEST_CASE("simulation/current") {
    auto scenario    = single();
    scenario.wmethod = swr::WithdrawalMethod::CURRENT;

    SUBCASE("percentage") {
        scenario.wr      = 12.0f;
        scenario.minimum = 0.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 * std::pow(0.99, 60)));
    }

    SUBCASE("minimum") {
        scenario.wr      = 1.0f;
        scenario.minimum = 0.03f;
        CHECK(first_terminal_value(scenario) == approx(850));
    }
}

TEST_CASE("simulation/vanguard") {
    auto scenario    = single();
    scenario.wmethod = swr::WithdrawalMethod::VANGUARD;
    scenario.minimum = 0.0f;
    scenario.wr      = 12.0f;
    scenario.years   = 2;

    SUBCASE("max_decrease") {
        // The second year should be 12% of 880, but cannot go below 98% of 120
        CHECK(first_terminal_value(scenario) == approx(1000 - 120 - 117.6));
    }

    SUBCASE("max_increase") {
        // The money doubles in the second year, but the withdrawals can only grow by 5%
        swr::get_start(scenario.values[0], first_year + 1, 1)->value = 2.0f;
        CHECK(first_terminal_value(scenario) == approx(2 * 880 - 126));
    }
}

TEST_CASE("simulation/die_with_zero/bounds") {
    auto scenario    = single();
    scenario.wmethod = swr::WithdrawalMethod::DIE_WITH_ZERO;

    SUBCASE("floor") {
        scenario.dwz_floor   = 24.0f;
        scenario.dwz_ceiling = 24.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 - 5 * 24));
    }

    SUBCASE("ceiling") {
        scenario.dwz_floor   = 0.0f;
        scenario.dwz_ceiling = 60.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 - 5 * 60));
    }
}

TEST_CASE("simulation/vpw") {
    auto scenario        = single();
    scenario.wmethod     = swr::WithdrawalMethod::VPW;
    scenario.years       = 10;
    scenario.dwz_floor   = 0.0f;
    scenario.dwz_ceiling = 1000.0f;

    const auto res = swr::simulation(scenario);

    REQUIRE_FALSE(res.error);
    REQUIRE_FALSE(res.spending_nominal.values.empty());
    REQUIRE(res.spending_nominal.values[0].size() == 10);

    // The first payment of an annuity at 5%, in percent of the portfolio, from 10 years to 1 year remaining
    const std::vector<double> percentages{12.334, 13.399, 14.735, 16.459, 18.764, 21.998, 26.858, 34.973, 51.220, 100.0};

    double value = 1000.0;
    for (size_t year = 0; year < 10; ++year) {
        CAPTURE(year);

        // Each month uses a twelfth of the percentage of the year, on the current value
        const double remaining = value * std::pow(1 - percentages[year] / 1200, 12);
        CHECK(res.spending_nominal.values[0][year] == approx(value - remaining));
        value = remaining;
    }

    CHECK(res.tv.values[0] == approx(value));
}

TEST_CASE("simulation/vpw/bounds") {
    auto scenario    = single();
    scenario.wmethod = swr::WithdrawalMethod::VPW;

    // Without bounds, more than 20% would be withdrawn the first year

    SUBCASE("floor") {
        scenario.years       = 2;
        scenario.dwz_floor   = 480.0f;
        scenario.dwz_ceiling = 480.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 - 2 * 480));
    }

    SUBCASE("ceiling") {
        scenario.dwz_floor   = 0.0f;
        scenario.dwz_ceiling = 60.0f;
        CHECK(first_terminal_value(scenario) == approx(1000 - 5 * 60));
    }
}

TEST_CASE("simulation/selection") {
    // The asset that is not used for withdrawals grows by 1% each month
    const double growth = 500 * std::pow(1.01, 60);

    SUBCASE("bonds") {
        auto scenario       = stocks_bonds(1.01f, 1.0f);
        scenario.wselection = swr::WithdrawalSelection::BONDS;
        CHECK(first_terminal_value(scenario) == approx(growth + 300));
    }

    SUBCASE("stocks") {
        auto scenario       = stocks_bonds(1.0f, 1.01f);
        scenario.wselection = swr::WithdrawalSelection::STOCKS;
        CHECK(first_terminal_value(scenario) == approx(growth + 300));
    }

    SUBCASE("leftover") {
        // 600 of withdrawals: the bonds are not enough, the rest comes from the stocks
        auto scenario       = stocks_bonds();
        scenario.wr         = 12.0f;
        scenario.wselection = swr::WithdrawalSelection::BONDS;
        CHECK(first_terminal_value(scenario) == approx(400));
    }
}

TEST_CASE("simulation/flexibility") {
    auto scenario                    = single();
    scenario.flexibility_threshold_1 = 0.9f;
    scenario.flexibility_threshold_2 = 0.5f;
    scenario.flexibility_change_1    = 0.5f;
    scenario.flexibility_change_2    = 0.0f;

    // The portfolio loses 20% directly, so all the withdrawals are cut in half
    scenario.values[0][0].value = 0.8f;

    SUBCASE("portfolio") {
        scenario.flexibility = swr::Flexibility::PORTFOLIO;
        CHECK(first_terminal_value(scenario) == approx(800 - 100));
    }

    SUBCASE("market") {
        // The highest market value is only known from the first month, so the loss must come after
        scenario.values[0][0].value = 1.0f;
        scenario.values[0][1].value = 0.8f;
        scenario.flexibility        = swr::Flexibility::MARKET;

        const double month = 40.0 / 12.0;
        CHECK(first_terminal_value(scenario) == approx((1000 - month) * 0.8 - 59 * month / 2));
    }

    SUBCASE("count") {
        // The withdrawals bring all the portfolios below 90%
        scenario.flexibility = swr::Flexibility::PORTFOLIO;
        const auto res       = swr::simulation(scenario);
        CHECK(res.flexible_successes == res.successes);
        CHECK(res.flexible_failures == 0);
    }
}

// Other sources of money

TEST_CASE("simulation/cash") {
    auto scenario         = single();
    scenario.initial_cash = 50.0f;
    CHECK(first_terminal_value(scenario) == approx(850));
}

TEST_CASE("simulation/social_security") {
    // The results must not depend on the frequency of withdrawals
    for (const size_t frequency : {1, 12}) {
        CAPTURE(frequency);

        auto scenario               = single();
        scenario.social_security    = true;
        scenario.withdraw_frequency = frequency;

        scenario.social_coverage = 0.25f;
        CHECK(first_terminal_value(scenario) == approx(850));

        scenario.social_coverage = 0.0f;
        scenario.social_amount   = 12.0f;
        CHECK(first_terminal_value(scenario) == approx(860));
    }
}

TEST_CASE("simulation/social_security/delay") {
    auto scenario            = single();
    scenario.social_security = true;
    scenario.social_coverage = 1.0f;
    scenario.social_delay    = 2;

    // Nothing to withdraw from the 24th month
    CHECK(first_terminal_value(scenario) == approx(1000 - 23 * 40.0 / 12.0));
}

TEST_CASE("simulation/pensions") {
    // 40 of withdrawals per year, the pension is received during the third and fourth years
    auto scenario     = single();
    scenario.pensions = {{2, 4, 12.0f}};

    const auto res = swr::simulation(scenario);
    REQUIRE_MESSAGE(!res.error, res.message);
    REQUIRE(res.spending_nominal.values.at(0).size() == 5);
    CHECK(res.spending_nominal.values[0][0] == approx(40.0f));
    CHECK(res.spending_nominal.values[0][1] == approx(40.0f));
    CHECK(res.spending_nominal.values[0][2] == approx(28.0f));
    CHECK(res.spending_nominal.values[0][3] == approx(28.0f));
    CHECK(res.spending_nominal.values[0][4] == approx(40.0f));

    // During the entire simulation
    scenario.pensions = {{0, 5, 12.0f}};
    CHECK(first_terminal_value(scenario) == approx(860.0f));

    // They are cumulative
    scenario.pensions = {{0, 5, 12.0f}, {2, 4, 12.0f}};
    CHECK(first_terminal_value(scenario) == approx(884.0f));
}

TEST_CASE("simulation/pensions/inflation") {
    // The pension covers all the withdrawals, this is only possible if both follow inflation
    auto scenario           = single();
    scenario.inflation_data = constant(1.01f);
    scenario.pensions       = {{0, 5, 40.0f}};
    CHECK(first_terminal_value(scenario) == approx(1000.0f));
}

TEST_CASE("simulation/locked") {
    // 40 of withdrawals per year for five years, 99 is only enough for 29 months
    auto scenario          = single();
    scenario.initial_value = 99.0f;
    scenario.wr            = 100.0f * 40.0f / 99.0f;
    CHECK(swr::simulation(scenario).success_rate == 0.0f);

    // The money must be accessible before the portfolio is empty
    scenario.locked = {{29, 121.0f}};
    CHECK(swr::simulation(scenario).success_rate == 100.0f);
    CHECK(first_terminal_value(scenario) == approx(20.0f));

    scenario.locked = {{30, 121.0f}};
    CHECK(swr::simulation(scenario).success_rate == 0.0f);

    // There can be several of them
    scenario.locked = {{12, 21.0f}, {34, 100.0f}};
    CHECK(first_terminal_value(scenario) == approx(20.0f));

    // It is not needed, and still locked at the end
    scenario        = single();
    scenario.locked = {{60, 500.0f}};
    CHECK(first_terminal_value(scenario) == approx(800.0f));
}

TEST_CASE("simulation/locked/returns") {
    // Same returns, fees and inflation as the portfolio, so the total must be the same
    for (const size_t months : {0, 1, 24, 59}) {
        CAPTURE(months);

        auto scenario           = single(1.01f);
        scenario.inflation_data = constant(1.002f);
        scenario.fees           = 0.01f;
        const auto expected     = first_terminal_value(scenario);

        scenario.initial_value = 600.0f;
        scenario.wr            = 100.0f * 40.0f / 600.0f;
        scenario.locked        = {{months, 400.0f}};
        CHECK(first_terminal_value(scenario) == approx(expected));
    }

    // It is invested with the same allocation
    auto scenario          = stocks_bonds(1.01f, 1.0f);
    scenario.rebalance     = swr::Rebalancing::MONTHLY;
    const auto expected    = first_terminal_value(scenario);
    scenario.initial_value = 600.0f;
    scenario.wr            = 100.0f * 40.0f / 600.0f;
    scenario.locked        = {{24, 400.0f}};
    CHECK(first_terminal_value(scenario) == approx(expected));
}

TEST_CASE("simulation/extra_income") {
    for (const size_t frequency : {1, 12}) {
        CAPTURE(frequency);

        auto scenario                = single();
        scenario.extra_income        = true;
        scenario.extra_income_amount = 12.0f;
        scenario.withdraw_frequency  = frequency;
        CHECK(first_terminal_value(scenario) == approx(860));

        // More income than spending does not add money
        scenario.extra_income_amount = 1000.0f;
        CHECK(first_terminal_value(scenario) == approx(1000));
    }
}

// Random simulations

TEST_CASE("simulation/random/constant") {
    // Almost without volatility, the result must be the same as with backtesting
    auto scenario              = stocks_bonds(1.01f, 1.002f);
    scenario.inflation_data    = constant(1.001f);
    scenario.exchange_set[0]   = true;
    scenario.exchange_rates[0] = constant(0.999f);
    scenario.simulations       = 50;

    const auto expected = first_terminal_value(scenario);

    add_tiny_volatility(scenario);

    SUBCASE("bootstrapping") {
        scenario.simulation = swr::Simulation::BOOTSTRAPPING;
    }

    SUBCASE("monte_carlo") {
        scenario.simulation = swr::Simulation::MONTE_CARLO;
    }

    const auto res = swr::simulation(scenario);

    REQUIRE_FALSE(res.error);
    CHECK(res.successes == 50);
    CHECK(res.tv.worst == approx(expected));
    CHECK(res.tv.best == approx(expected));
}

TEST_CASE("simulation/monte_carlo/exchange_rates") {
    // Only the exchange rate is volatile, with a standard deviation of 2% per month
    auto scenario        = stocks_bonds();
    scenario.wr          = 0.0f;
    scenario.simulation  = swr::Simulation::MONTE_CARLO;
    scenario.simulations = 10000;
    add_tiny_volatility(scenario);

    for (size_t i = 0; i < 2; ++i) {
        scenario.exchange_set[i]   = true;
        scenario.exchange_rates[i] = alternate(std::exp(0.02f), std::exp(-0.02f));
    }

    const auto res = swr::simulation(scenario);
    REQUIRE_FALSE(res.error);

    // The volatility must come from the exchange rate and not from the asset (this would be almost 0). And both assets must
    // share the same exchange rate, otherwise the volatility would be about 30% lower. The standard error is 0.7%.
    CHECK(stddev_log(res.tv.values) == doctest::Approx(0.02 * std::sqrt(60)).epsilon(0.06).scale(0.0));
}

// Validation

TEST_CASE("simulation/period") {
    SUBCASE("adapted to the data") {
        auto scenario       = single();
        scenario.start_year = 1900;
        scenario.end_year   = 2015;

        const auto res = swr::simulation(scenario);
        CHECK_FALSE(res.error);
        CHECK(res.message.contains("2000:2015"));
        CHECK(scenario.start_year == first_year);
    }

    SUBCASE("reduced duration") {
        auto scenario  = single();
        scenario.years = 30;

        const auto res = swr::simulation(scenario);
        CHECK_FALSE(res.error);
        CHECK(res.message.contains("reduced to 20"));
        CHECK(scenario.years == 20);
        CHECK(res.successes == 12);
    }

    SUBCASE("invalid") {
        auto scenario       = single();
        scenario.start_year = 2010;
        scenario.end_year   = 2010;
        CHECK(error_message(scenario).contains("end year must be higher"));
    }

    SUBCASE("out of the data") {
        auto scenario       = single();
        scenario.start_year = 1900;
        scenario.end_year   = 1950;
        CHECK(error_message(scenario).contains("out of the historical data"));

        scenario.strict_validation = false;
        CHECK(error_message(scenario).contains("period is invalid"));
    }

    SUBCASE("no years") {
        auto scenario  = single();
        scenario.years = 0;
        CHECK(error_message(scenario).contains("at least 1"));
    }
}

TEST_CASE("simulation/assets") {
    // From one to eight assets with the same allocation, without any withdrawal
    for (size_t n = 1; n <= 8; ++n) {
        CAPTURE(n);

        std::string        portfolio;
        std::vector<float> returns;
        double             expected = 0.0;

        for (size_t i = 0; i < n; ++i) {
            portfolio += std::string(1, 'a' + i) + ":" + std::to_string(100.0 / n) + ";";
            returns.push_back(1.0f + 0.002f * i);
            expected += 1000.0 / n * std::pow(1.0 + 0.002 * i, 60);
        }

        auto scenario = make_scenario(portfolio, returns);
        scenario.wr   = 0.0f;
        CHECK(first_terminal_value(scenario) == approx(expected));

        // The withdrawals use all the assets
        auto constant_scenario = make_scenario(portfolio, std::vector<float>(n, 1.0f));
        CHECK(first_terminal_value(constant_scenario) == approx(800));
    }
}

TEST_CASE("simulation/invalid/assets") {
    CHECK(error_message(make_scenario("", {})).contains("number of assets"));
    CHECK(error_message(make_scenario("a:1;b:1;c:1;d:1;e:1;f:1;g:1;h:1;i:1;", std::vector<float>(9, 1.0f))).contains("number of assets"));
}

TEST_CASE("simulation/invalid/exchange_rates") {
    auto scenario = single();
    scenario.exchange_rates.clear();
    CHECK(error_message(scenario).contains("no exchange rates"));
}

TEST_CASE("simulation/invalid/withdrawal_method") {
    auto scenario               = single();
    scenario.withdraw_frequency = 12;

    for (const auto method : {swr::WithdrawalMethod::VANGUARD, swr::WithdrawalMethod::DIE_WITH_ZERO, swr::WithdrawalMethod::VPW}) {
        scenario.wmethod = method;
        CHECK(error_message(scenario).contains("only implemented with monthly withdrawals"));
    }

    scenario.wmethod    = swr::WithdrawalMethod::CAPE;
    scenario.simulation = swr::Simulation::MONTE_CARLO;
    CHECK(error_message(scenario).contains("only works with BACKTESTING"));
}

TEST_CASE("simulation/invalid/selection") {
    auto one       = single();
    one.wselection = swr::WithdrawalSelection::BONDS;
    CHECK(error_message(one).contains("two assets"));

    auto gold       = make_scenario("us_stocks:50;gold:50;", {1.0f, 1.0f});
    gold.wselection = swr::WithdrawalSelection::BONDS;
    CHECK(error_message(gold).contains("bonds and stocks"));
}

TEST_CASE("simulation/invalid/glidepath") {
    auto scenario      = stocks_bonds();
    scenario.glidepath = true;
    scenario.gp_goal   = 40.0f;

    CHECK(error_message(scenario).contains("Invalid pass"));

    // The goal must be in the direction of the pass
    scenario.gp_pass = 1.0f;
    CHECK(error_message(scenario).contains("Invalid goal/pass"));

    scenario.gp_pass   = -1.0f;
    scenario.rebalance = swr::Rebalancing::YEARLY;
    CHECK(error_message(scenario).contains("Invalid rebalancing"));
}

TEST_CASE("simulation/invalid/flexibility") {
    auto scenario        = single();
    scenario.flexibility = swr::Flexibility::PORTFOLIO;

    CHECK(error_message(scenario).contains("first threshold"));

    scenario.flexibility_threshold_1 = 0.9f;
    scenario.initial_cash            = 10.0f;
    CHECK(error_message(scenario).contains("cash"));

    scenario.wmethod = swr::WithdrawalMethod::CURRENT;
    CHECK(error_message(scenario).contains("withdrawal method"));
}

// Results

TEST_CASE("results/terminal_values") {
    swr::results res;

    res.tv.record(30, 10, 2026);
    res.tv.record(10, 11, 2026);
    res.tv.record(20, 12, 2026);
    res.tv.compute();
    CHECK(res.tv.worst == 10.0f);
    CHECK(res.tv.median == 20.0f);
    CHECK(res.tv.best == 30.0f);
    CHECK(res.tv.average == 20.0f);

    // The upper of the two middle values
    res.tv.record(40, 01, 2027);
    res.tv.compute();
    CHECK(res.tv.median == 30.0f);

    res.tv.values.clear();
    res.tv.record(10, 11, 2026);
    res.tv.record(20, 12, 2026);
    res.tv.compute();
    CHECK(res.tv.median == 20.0f);

    res.tv.values.clear();
    res.tv.record(10, 11, 2026);
    res.tv.compute();
    CHECK(res.tv.median == 10.0f);
}

TEST_CASE("results/spending") {
    swr::results                    res;
    std::vector<std::vector<float>> spending{{100, 160, 150}, {100, 40, 45}, {100, 100, 100}};

    res.spending_nominal.values = spending;
    res.spending_nominal.compute(3);

    CHECK(res.spending_nominal.minimum == approx(185.0 / 3));
    CHECK(res.spending_nominal.median == approx(100));
    CHECK(res.spending_nominal.maximum == approx(410.0 / 3));
    CHECK(res.spending_nominal.average == approx(895.0 / 9));

    CHECK(res.spending_nominal.years_compared == 6);
    CHECK(res.spending_nominal.years_large == 2);
    CHECK(res.spending_nominal.years_small == 2);
    CHECK(res.spending_nominal.years_volatile_up == 2);
    CHECK(res.spending_nominal.years_volatile_down == 1);
    CHECK(res.spending_nominal.percentage(3) == approx(50));
}

TEST_CASE("results/spending/empty") {
    swr::results                    res;
    res.spending_nominal.compute(30);

    CHECK(res.spending_nominal.average == 0.0f);
    CHECK(res.spending_nominal.percentage(0) == 0.0f);
}

TEST_CASE("results/record_failure") {
    swr::results res;

    res.record_failure(100, 1, 2000);
    res.record_failure(50, 2, 2001);
    res.record_failure(70, 3, 2002);

    CHECK(res.worst_duration == 50);
    CHECK(res.worst_starting_month == 2);
    CHECK(res.worst_starting_year == 2001);
}

TEST_CASE("rebalancing/parse") {
    for (const auto* name : {"none", "monthly", "yearly", "threshold"}) {
        std::stringstream ss;
        ss << swr::parse_rebalance(name);
        CHECK(ss.str() == name);
    }
}
