//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <string>
#include <vector>

#include "doctest.h"

#include "simulation.hpp"
#include "utils.hpp"

// These tests read stock-data, they must run from the root of the repository

namespace {

swr::scenario make_scenario(const std::string& portfolio, swr::Rebalancing rebalance) {
    swr::scenario scenario;
    scenario.portfolio      = swr::parse_portfolio(portfolio, false);
    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, "us_inflation");
    REQUIRE(swr::prepare_exchange_rates(scenario, "usd"));

    scenario.years              = 30;
    scenario.start_year         = 1871;
    scenario.end_year           = 2024;
    scenario.withdraw_frequency = 12;
    scenario.rebalance          = rebalance;
    scenario.threshold          = 0.05f;
    scenario.strict_validation  = false;

    return scenario;
}

// success_rates only simulates some of the rates for each starting month, because it assumes that a rate
// can only be successful if all the lower rates are. The results must match a complete simulation of each rate.
void check_success_rates(swr::scenario scenario) {
    // From rates that always succeed to rates that often fail
    std::vector<float> rates;
    for (float wr = 2.0f; wr <= 8.0f; wr += 0.5f) {
        rates.push_back(wr);
    }

    scenario.light_mode = true;
    const auto graph    = swr::success_rates(scenario, rates);
    scenario.light_mode = false;

    REQUIRE_MESSAGE(!graph.error, graph.message);
    REQUIRE(graph.success_rates.size() == rates.size());

    // Make sure that the comparison is not between constants
    CHECK(graph.success_rates.front() > graph.success_rates.back());

    for (size_t i = 0; i < rates.size(); ++i) {
        CAPTURE(rates[i]);

        auto rate_scenario = scenario;
        rate_scenario.wr   = rates[i];
        const auto res     = swr::simulation(rate_scenario);

        REQUIRE_MESSAGE(!res.error, res.message);
        CHECK(graph.success_rates[i] == doctest::Approx(res.success_rate));
    }
}

} // namespace

TEST_CASE("success_rates/rebalance") {
    for (const auto rebalance : {swr::Rebalancing::NONE, swr::Rebalancing::MONTHLY, swr::Rebalancing::YEARLY, swr::Rebalancing::THRESHOLD}) {
        CAPTURE(rebalance);
        check_success_rates(make_scenario("us_stocks:60;us_bonds:40;", rebalance));
    }
}

TEST_CASE("success_rates/assets") {
    check_success_rates(make_scenario("us_stocks:100;", swr::Rebalancing::NONE));
    check_success_rates(make_scenario("us_stocks:60;us_bonds:30;gold:10;", swr::Rebalancing::YEARLY));
}

TEST_CASE("success_rates/options") {
    auto scenario = make_scenario("us_stocks:60;us_bonds:40;", swr::Rebalancing::NONE);

    SUBCASE("current") {
        scenario.wmethod = swr::WithdrawalMethod::CURRENT;
    }

    SUBCASE("smart_cash") {
        scenario.initial_cash = 100.0f;
        scenario.cash_simple  = false;
    }

    SUBCASE("social_security") {
        scenario.social_security = true;
        scenario.social_delay    = 10;
        scenario.social_amount   = 10.0f;
    }

    SUBCASE("extra_income") {
        scenario.extra_income        = true;
        scenario.extra_income_amount = 10.0f;
    }

    SUBCASE("selection") {
        scenario.wselection = swr::WithdrawalSelection::BONDS;
    }

    SUBCASE("glidepath") {
        scenario.glidepath = true;
        scenario.gp_pass   = 0.2f;
        scenario.gp_goal   = 90.0f;
    }

    SUBCASE("final_threshold") {
        scenario.final_threshold = 0.5f;
    }

    check_success_rates(scenario);
}

TEST_CASE("success_rates/error") {
    auto scenario     = make_scenario("us_stocks:100;", swr::Rebalancing::NONE);
    scenario.end_year = scenario.start_year;

    const auto graph = swr::success_rates(scenario, {3.0f, 4.0f});

    CHECK(graph.error);
    CHECK_FALSE(graph.message.empty());
    CHECK(graph.success_rates.empty());
}
