//=======================================================================G
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <string>
#include <iostream>
#include <string_view>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <optional>

#include "data.hpp"
#include "portfolio.hpp"
#include "simulation.hpp"
#include "utils.hpp"
#include "server.hpp"

#include "cpp_utils/parallel.hpp"
#include "cpp_utils/thread_pool.hpp"

#include <httplib.h>

namespace {

httplib::Server* server_ptr = nullptr;

void server_signal_handler(int signum) {
    std::cout << "Received signal (" << signum << ")\n";

    if (server_ptr) {
        server_ptr->stop();
    }
}

void install_signal_handler() {
    struct sigaction action{};
    sigemptyset(&action.sa_mask);
    action.sa_flags   = 0;
    action.sa_handler = server_signal_handler;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    std::cout << "Installed the signal handler\n";
}

// The message must never contain user input since it is not escaped
void set_error(httplib::Response& res, std::string_view message) {
    res.set_content(std::format(R"({{"results": {{"message": "{}", "error": true}}}})", message), "text/json");
}

bool check_parameters(const httplib::Request& req, httplib::Response& res, const std::vector<const char*>& parameters) {
    using namespace std::string_literals;
    for (const auto& param : parameters) {
        if (!req.has_param(param)) {
            set_error(res, "Missing parameter "s + param);
            return false;
        }
    }

    return true;
}

// Upper bound for all the parameters that are an amount of money
constexpr double max_amount = 1e12;

// Read numeric parameters and make sure that they are inside their expected range.
// Only the first error is kept. The caller must check valid() before using the values.
struct number_reader {
    const httplib::Request& req;
    std::string             error;

    bool valid() const {
        return error.empty();
    }

    // As before, an empty or missing parameter is considered to be zero
    double number(const char* name, double min, double max) {
        const double value = strtod(req.get_param_value(name).c_str(), nullptr);

        // This is written so that NaN is rejected as well
        if (!(value >= min && value <= max)) {
            if (error.empty()) {
                error = std::format("Invalid value for parameter {} (must be between {} and {})", name, min, max);
            }

            return min;
        }

        return value;
    }

    // The bounds must fit in an int
    int integer(const char* name, int min, int max) {
        return static_cast<int>(number(name, min, max));
    }
};

// The names are used to build file paths, so only known names can be accepted from the outside

bool valid_asset(std::string_view asset) {
    static constexpr std::array<std::string_view, 12> assets{"us_stocks",
                                                             "us_bonds",
                                                             "ex_us_stocks",
                                                             "commodities",
                                                             "gold",
                                                             "cash",
                                                             "ch_stocks",
                                                             "ch_bonds",
                                                             "ch_houses",
                                                             "ch_apartments",
                                                             "ch_buildings",
                                                             "legacy_ch_stocks"};

    // The variants supported by load_values
    static constexpr std::array<std::string_view, 8> suffixes{"_x2", "_l1p1", "_l1p2", "_l1p3", "_l1p4", "_l1p5", "_l2", "_l3"};

    for (const auto& suffix : suffixes) {
        if (asset.ends_with(suffix)) {
            asset.remove_suffix(suffix.size());
            break;
        }
    }

    return std::ranges::contains(assets, asset);
}

bool valid_inflation(std::string_view inflation) {
    return inflation == "us_inflation" || inflation == "ch_inflation" || inflation == "no_inflation";
}

// Parse the portfolio, returns an empty portfolio if it is invalid
std::vector<swr::allocation> parse_valid_portfolio(const std::string& portfolio_str) {
    // parse_portfolio expects each position to be asset:allocation;
    for (size_t start = 0, end = 0; (end = portfolio_str.find(';', start)) != std::string::npos; start = end + 1) {
        if (!std::string_view(portfolio_str).substr(start, end - start).contains(':')) {
            return {};
        }
    }

    auto portfolio = swr::parse_portfolio(portfolio_str, true);

    // Reject any invalid asset
    for (const auto& position : portfolio) {
        if (!valid_asset(position.asset) || !(position.allocation >= 0.0f && position.allocation <= max_amount)) {
            return {};
        }
    }

    std::erase_if(portfolio, [](const auto& position) { return position.allocation == 0.0f; });

    return portfolio;
}

void server_simple_api(const httplib::Request& req, httplib::Response& res) {
    if (!check_parameters(req, res, {"inflation", "years", "wr", "start", "end"})) {
        return;
    }

    if (!req.has_param("portfolio")) {
        if (!check_parameters(req, res, {"p_us_stocks", "p_us_bonds", "p_commodities", "p_gold", "p_cash", "p_ex_us_stocks"})) {
            return;
        }
    }

    auto start = std::chrono::high_resolution_clock::now();

    swr::scenario scenario;

    // Let the simulation find the period if necessary
    scenario.strict_validation = false;

    // Don't run for too long
    scenario.timeout_msecs = 200;

    auto inflation = req.get_param_value("inflation");
    if (req.has_param("inflation2")) {
        inflation = req.get_param_value("inflation2");
    }

    if (!valid_inflation(inflation)) {
        set_error(res, "Invalid inflation");
        return;
    }

    number_reader params{req, {}};

    // Parse the parameters
    scenario.wr         = params.number("wr", 0, 100);
    scenario.years      = params.integer("years", 1, 500);
    scenario.start_year = params.integer("start", 0, 9999);
    scenario.end_year   = params.integer("end", 0, 9999);

    // Parse the portfolio
    std::string portfolio_base;
    if (req.has_param("portfolio")) {
        portfolio_base     = req.get_param_value("portfolio");
        scenario.portfolio = parse_valid_portfolio(portfolio_base);
    } else {
        portfolio_base     = std::format("us_stocks:{};us_bonds:{};commodities:{};ch_houses:{};ch_apartments:{};ch_buildings:{};gold:{};cash:{};ex_us_stocks:{};ch_stocks:{};ch_bonds:{};",
                                         req.get_param_value("p_us_stocks"),
                                         req.get_param_value("p_us_bonds"),
                                         req.get_param_value("p_commodities"),
                                         req.get_param_value("p_ch_houses"),
                                         req.get_param_value("p_ch_apartments"),
                                         req.get_param_value("p_ch_buildings"),
                                         req.get_param_value("p_gold"),
                                         req.get_param_value("p_cash"),
                                         req.get_param_value("p_ex_us_stocks"),
                                         req.get_param_value("p_ch_stocks"),
                                         req.get_param_value("p_ch_bonds"));
        scenario.portfolio = parse_valid_portfolio(portfolio_base);
    }

    if (std::abs(swr::total_allocation(scenario.portfolio) - 100.0f) >= 0.5f) {
        set_error(res, "Invalid portfolio (must sum to 100%)");
        return;
    }

    // Parse the optional parameters

    scenario.rebalance = swr::Rebalancing::NONE;
    if (req.has_param("rebalance")) {
        auto param = req.get_param_value("rebalance");

        if (param == "none") {
            scenario.rebalance = swr::Rebalancing::NONE;
        } else if (param == "monthly") {
            scenario.rebalance = swr::Rebalancing::MONTHLY;
        } else if (param == "yearly") {
            scenario.rebalance = swr::Rebalancing::YEARLY;
        } else if (param == "threshold") {
            scenario.rebalance = swr::Rebalancing::THRESHOLD;
        }
    }

    if (req.has_param("rebalance_threshold")) {
        scenario.threshold = params.number("rebalance_threshold", 0, 100) / 100.0f;
    } else {
        scenario.threshold = 0.01;
    }

    if (req.has_param("initial")) {
        scenario.initial_value = params.number("initial", 1, max_amount);
    } else {
        scenario.initial_value = 1000.0f;
    }

    if (req.has_param("fees")) {
        scenario.fees = params.number("fees", 0, 100) / 100.0f;
    } else {
        scenario.fees = 0.001; // 0.1% fees
    }

    if (req.has_param("final_threshold")) {
        scenario.final_threshold = params.number("final_threshold", 0, 10000) / 100.0f;
    } else {
        scenario.final_threshold = 0.0f; // 0.1% fees
    }

    if (req.has_param("final_inflation")) {
        scenario.final_inflation = req.get_param_value("final_inflation") == "true";
    } else {
        scenario.final_inflation = true;
    }

    if (req.has_param("social_security")) {
        scenario.social_security = req.get_param_value("social_security") == "true";
    } else {
        scenario.social_security = false;
    }

    if (req.has_param("social_delay")) {
        scenario.social_delay = params.number("social_delay", 0, 200);
    } else {
        scenario.social_delay = 0;
    }

    if (req.has_param("social_coverage")) {
        scenario.social_coverage = params.number("social_coverage", 0, 100) / 100.0f;
    } else {
        scenario.social_coverage = 0;
    }

    if (req.has_param("social_amount")) {
        scenario.social_amount = params.number("social_amount", 0, max_amount);
    } else {
        scenario.social_amount = 0;
    }

    if (req.has_param("withdraw_frequency")) {
        scenario.withdraw_frequency = params.integer("withdraw_frequency", 1, 1200);
    } else {
        scenario.withdraw_frequency = 12;
    }

    if (req.has_param("withdraw_minimum")) {
        scenario.minimum = params.number("withdraw_minimum", 0, 100) / 100.0f;
    } else {
        scenario.minimum = 0.03;
    }

    if (req.has_param("withdraw_method")) {
        scenario.wmethod = req.get_param_value("withdraw_method") == "current" ? swr::WithdrawalMethod::CURRENT : swr::WithdrawalMethod::STANDARD;
    } else {
        scenario.wmethod = swr::WithdrawalMethod::STANDARD;
    }

    scenario.wselection = swr::WithdrawalSelection::ALLOCATION;
    if (req.has_param("withdraw_selection")) {
        auto selection = req.get_param_value("withdraw_selection");

        if (selection == "stocks") {
            scenario.wselection = swr::WithdrawalSelection::STOCKS;
        } else if (selection == "bonds") {
            scenario.wselection = swr::WithdrawalSelection::BONDS;
        }
    }

    if (req.has_param("initial_cash")) {
        scenario.initial_cash = params.number("initial_cash", 0, max_amount);
    } else {
        scenario.initial_cash = 0.0f;
    }

    if (req.has_param("cash_method")) {
        scenario.cash_simple = req.get_param_value("cash_method") == "smart" ? false : true;
    } else {
        scenario.cash_simple = true;
    }

    if (req.has_param("gp")) {
        scenario.glidepath = req.get_param_value("gp") == "true";
    } else {
        scenario.glidepath = false;
    }

    if (req.has_param("gp_pass")) {
        scenario.gp_pass = params.number("gp_pass", -100, 100);
    } else {
        scenario.gp_pass = 0.0f;
    }

    if (req.has_param("gp_goal")) {
        scenario.gp_goal = params.number("gp_goal", 0, 100);
    } else {
        scenario.gp_goal = 0.0f;
    }

    if (req.has_param("extra_income_amount")) {
        scenario.extra_income_amount = params.number("extra_income_amount", -max_amount, max_amount);
        scenario.extra_income        = scenario.extra_income_amount > 0.0f;
    } else {
        scenario.extra_income = false;
    }

    std::string currency = "usd";
    if (req.has_param("currency")) {
        currency = req.get_param_value("currency") == "chf" ? "chf" : "usd";
    }

    if (req.has_param("simulation")) {
        auto simulation = req.get_param_value("simulation");

        if (simulation == "backtesting") {
            scenario.simulation = swr::Simulation::BACKTESTING;
        } else if (simulation == "bootstrapping") {
            scenario.simulation = swr::Simulation::BOOTSTRAPPING;
        } else if (simulation == "monte_carlo") {
            scenario.simulation = swr::Simulation::MONTE_CARLO;
        }

        scenario.simulations = 2500;
    } else {
        scenario.simulation = swr::Simulation::BACKTESTING;
    }

    if (!params.valid()) {
        set_error(res, params.error);
        return;
    }

    if (scenario.portfolio.empty()) {
        set_error(res, "Invalid portfolio");
        return;
    }

    std::cout << "DEBUG: Request " << scenario << "\n";

    swr::normalize_portfolio(scenario.portfolio);

    scenario.values = swr::load_values(scenario.portfolio);

    if (scenario.values.empty()) {
        res.set_content(R"({"results": {"message":"Error: Invalid portfolio", "error": true}})", "text/json");
        return;
    }

    // This needs valid values
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    if (scenario.inflation_data.empty()) {
        res.set_content(R"({"results": {"message":"Error: Invalid inflation", "error": true}})", "text/json");
        return;
    }

    if (!prepare_exchange_rates(scenario, currency)) {
        res.set_content(R"({"results": {"message":"Error: Invalid exchange data", "error": true}})", "text/json");
        return;
    }

    auto results = simulation(scenario);

    std::cout << "DEBUG: Response"
              << " error=" << results.error << " message=" << results.message << " success_rate=" << results.success_rate << "\n";

    std::stringstream ss;

    ss << std::fixed << std::setprecision(2);

    ss << "{ \"results\": {\n";
    ss << "  \"successes\": " << results.successes << ",\n";
    ss << "  \"failures\": " << results.failures << ",\n";
    ss << "  \"success_rate\": " << results.success_rate << ",\n";
    ss << "  \"tv_average\": " << results.tv.average << ",\n";
    ss << "  \"tv_median\": " << results.tv.median << ",\n";
    ss << "  \"real_tv_average\": " << results.tv_real.average << ",\n";
    ss << "  \"real_tv_median\": " << results.tv_real.median << ",\n";
    ss << "  \"worst_duration\": " << results.worst_duration << ",\n";
    ss << "  \"worst_starting_month\": " << results.worst_starting_month << ",\n";
    ss << "  \"worst_starting_year\": " << results.worst_starting_year << ",\n";
    ss << "  \"worst_tv\": " << results.tv.worst << ",\n";
    ss << "  \"worst_tv_month\": " << results.tv.worst_month << ",\n";
    ss << "  \"worst_tv_year\": " << results.tv.worst_year << ",\n";
    ss << "  \"best_tv\": " << results.tv.best << ",\n";
    ss << "  \"best_tv_month\": " << results.tv.best_month << ",\n";
    ss << "  \"best_tv_year\": " << results.tv.best_year << ",\n";
    ss << "  \"real_worst_tv\": " << results.tv_real.worst << ",\n";
    ss << "  \"real_worst_tv_month\": " << results.tv_real.worst_month << ",\n";
    ss << "  \"real_worst_tv_year\": " << results.tv_real.worst_year << ",\n";
    ss << "  \"real_best_tv\": " << results.tv_real.best << ",\n";
    ss << "  \"real_best_tv_month\": " << results.tv_real.best_month << ",\n";
    ss << "  \"real_best_tv_year\": " << results.tv_real.best_year << ",\n";
    ss << "  \"withdrawn_per_year\": " << (results.successes ? results.withdrawn_per_year : 0) << ",\n";

    ss << "  \"spending_average\": " << results.spending_nominal.average << ",\n";
    ss << "  \"spending_minimum\": " << results.spending_nominal.minimum << ",\n";
    ss << "  \"spending_maximum\": " << results.spending_nominal.maximum << ",\n";
    ss << "  \"spending_median\": " << results.spending_nominal.median << ",\n";
    ss << "  \"years_large_spending\": " << results.spending_nominal.years_large << ",\n";
    ss << "  \"years_small_spending\": " << results.spending_nominal.years_small << ",\n";
    ss << "  \"years_volatile_up_spending\": " << results.spending_nominal.years_volatile_up<< ",\n";
    ss << "  \"years_volatile_down_spending\": " << results.spending_nominal.years_volatile_down<< ",\n";
    ss << "  \"years_large_spending_percentage\": " << results.spending_nominal.percentage(results.spending_nominal.years_large) << ",\n";
    ss << "  \"years_small_spending_percentage\": " << results.spending_nominal.percentage(results.spending_nominal.years_small) << ",\n";
    ss << "  \"years_volatile_up_spending_percentage\": " << results.spending_nominal.percentage(results.spending_nominal.years_volatile_up) << ",\n";
    ss << "  \"years_volatile_down_spending_percentage\": " << results.spending_nominal.percentage(results.spending_nominal.years_volatile_down) << ",\n";

    ss << "  \"real_spending_average\": " << results.spending_real.average << ",\n";
    ss << "  \"real_spending_minimum\": " << results.spending_real.minimum << ",\n";
    ss << "  \"real_spending_maximum\": " << results.spending_real.maximum << ",\n";
    ss << "  \"real_spending_median\": " << results.spending_real.median << ",\n";
    ss << "  \"real_years_large_spending\": " << results.spending_real.years_large << ",\n";
    ss << "  \"real_years_small_spending\": " << results.spending_real.years_small << ",\n";
    ss << "  \"real_years_volatile_up_spending\": " << results.spending_real.years_volatile_up<< ",\n";
    ss << "  \"real_years_volatile_down_spending\": " << results.spending_real.years_volatile_down<< ",\n";
    ss << "  \"real_years_large_spending_percentage\": " << results.spending_real.percentage(results.spending_real.years_large) << ",\n";
    ss << "  \"real_years_small_spending_percentage\": " << results.spending_real.percentage(results.spending_real.years_small) << ",\n";
    ss << "  \"real_years_volatile_up_spending_percentage\": " << results.spending_real.percentage(results.spending_real.years_volatile_up) << ",\n";
    ss << "  \"real_years_volatile_down_spending_percentage\": " << results.spending_real.percentage(results.spending_real.years_volatile_down) << ",\n";

    ss << "  \"wr_results\": {\n";

    if (!results.error) {
        std::vector<float> wr_rates;
        for (float wr = 3.0f; wr <= 6.0f; wr += 0.25f) {
            wr_rates.push_back(wr);
        }

        // Add the requested rate, unless it has the same name as another rate, once rounded
        auto wr_name = [](float wr) { return std::format("{:.2f}", wr); };
        if (!std::ranges::contains(wr_rates, wr_name(scenario.wr), wr_name)) {
            wr_rates.insert(std::ranges::upper_bound(wr_rates, scenario.wr), scenario.wr);
        }

        auto wr_scenario = scenario;
        wr_scenario.light_mode = true;
        auto wr_results = swr::success_rates(wr_scenario, wr_rates);

        if (wr_results.error){
            results.error = true;
            results.message = wr_results.message;
        } else {
            for (size_t i = 0; i < wr_rates.size(); ++i) {
                const float wr = wr_rates[i];
                const float success_rate = wr_results.success_rates[i];
                
                if (i < wr_rates.size() - 1) {
                    ss << "  \"" << wr_name(wr) << "\": " << success_rate << ",\n";
                } else {
                    ss << "  \"" << wr_name(wr) << "\": " << success_rate << "\n";
                }
            }
        }
    }

    ss << "  },\n";
    ss << R"(  "message": ")" << results.message << "\",\n";
    ss << "  \"error\": " << (results.error ? "true" : "false") << "\n";
    ss << "}}";

    res.set_content(ss.str(), "text/json");

    auto stop     = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(stop - start).count();
    std::cout << "DEBUG: Simulated in " << duration << "ms\n";
}

void server_retirement_api(const httplib::Request& req, httplib::Response& res) {
    if (!check_parameters(req, res, {"expenses", "income", "wr", "sr", "nw"})) {
        return;
    }

    auto start = std::chrono::high_resolution_clock::now();

    swr::scenario scenario;

    // Don't run for too long
    scenario.timeout_msecs = 200;

    number_reader params{req, {}};

    // Parse the parameters
    scenario.wr          = params.number("wr", 0.01, 100);
    const float sr       = params.number("sr", -100, 100);
    const float income   = params.number("income", 0, max_amount);
    const float expenses = params.number("expenses", 0, max_amount);
    float       nw       = params.number("nw", -max_amount, max_amount);

    if (!params.valid()) {
        set_error(res, params.error);
        return;
    }

    // Parse the optional parameters

    scenario.rebalance = swr::Rebalancing::NONE;
    if (req.has_param("rebalance")) {
        auto param = req.get_param_value("rebalance");

        if (param == "none") {
            scenario.rebalance = swr::Rebalancing::NONE;
        } else if (param == "monthly") {
            scenario.rebalance = swr::Rebalancing::MONTHLY;
        } else if (param == "yearly") {
            scenario.rebalance = swr::Rebalancing::YEARLY;
        }
    }

    const float returns = 7.0f;

    std::cout << "DEBUG: Retirement Request wr=" << scenario.wr << " sr=" << sr << " nw=" << nw << " income=" << income << " expenses=" << expenses
              << " rebalance=" << scenario.rebalance << "\n";

    const float fi_number = expenses * (100.0f / scenario.wr);

    size_t months = 0;
    if (nw < fi_number && !income) {
        months = 12 * 1000;
    } else {
        while (nw < fi_number && months < 1200) {
            nw *= 1.0f + (returns / 100.0f) / 12.0f;
            nw += (income * sr / 100.0f) / 12.0f;
            ++months;
        }
    }

    // For now cannot be configured
    scenario.withdraw_frequency = 12;
    scenario.threshold          = 0.0f;
    scenario.start_year         = 1871;
    scenario.end_year           = 2022;

    auto portfolio_100 = swr::parse_portfolio("us_stocks:100;", false);
    auto values_100    = swr::load_values(portfolio_100);

    auto portfolio_60 = swr::parse_portfolio("us_stocks:60;us_bonds:40;", false);
    auto values_60    = swr::load_values(portfolio_60);

    auto portfolio_40 = swr::parse_portfolio("us_stocks:40;us_bonds:60;", false);
    auto values40     = swr::load_values(portfolio_40);

    scenario.inflation_data = swr::load_inflation(values_100, "us_inflation");

    scenario.portfolio = portfolio_100;
    scenario.values    = values_100;
    prepare_exchange_rates(scenario, "usd");

    scenario.years      = 30;
    auto results_30_100 = simulation(scenario);
    scenario.years      = 40;
    auto results_40_100 = simulation(scenario);
    scenario.years      = 50;
    auto results_50_100 = simulation(scenario);

    scenario.portfolio = portfolio_60;
    scenario.values    = values_60;
    prepare_exchange_rates(scenario, "usd");

    scenario.years     = 30;
    auto results_30_60 = simulation(scenario);
    scenario.years     = 40;
    auto results_40_60 = simulation(scenario);
    scenario.years     = 50;
    auto results_50_60 = simulation(scenario);

    scenario.portfolio = portfolio_40;
    scenario.values    = values40;
    prepare_exchange_rates(scenario, "usd");

    scenario.years     = 30;
    auto results_30_40 = simulation(scenario);
    scenario.years     = 40;
    auto results_40_40 = simulation(scenario);
    scenario.years     = 50;
    auto results_50_40 = simulation(scenario);

    bool        error = false;
    std::string message;
    if (results_50_40.error) {
        error   = true;
        message = results_50_40.message;
    } else if (results_40_40.error) {
        error   = true;
        message = results_40_40.message;
    } else if (results_30_40.error) {
        error   = true;
        message = results_30_40.message;
    } else if (results_50_60.error) {
        error   = true;
        message = results_50_60.message;
    } else if (results_40_60.error) {
        error   = true;
        message = results_40_60.message;
    } else if (results_30_60.error) {
        error   = true;
        message = results_30_60.message;
    } else if (results_50_100.error) {
        error   = true;
        message = results_50_100.message;
    } else if (results_40_100.error) {
        error   = true;
        message = results_40_100.message;
    } else if (results_30_100.error) {
        error   = true;
        message = results_30_100.message;
    }

    if (error) {
        std::cout << "ERROR: Simulation error: " << message << "\n";
    }

    std::stringstream ss;

    ss << std::fixed << std::setprecision(2);

    ss << "{ \"results\": {\n"
       << R"(  "message": ")" << message << "\",\n"
       << "  \"error\": " << (error ? "true" : "false") << ",\n"
       << "  \"fi_number\": " << std::setprecision(2) << std::fixed << fi_number << ",\n"
       << "  \"years\": " << months / 12 << ",\n"
       << "  \"months\": " << months % 12 << ",\n"
       << "  \"success_rate_100\": " << results_30_100.success_rate << ",\n"
       << "  \"success_rate_60\": " << results_30_60.success_rate << ",\n"
       << "  \"success_rate_40\": " << results_30_40.success_rate << ",\n"
       << "  \"success_rate40_100\": " << results_40_100.success_rate << ",\n"
       << "  \"success_rate40_60\": " << results_40_60.success_rate << ",\n"
       << "  \"success_rate40_40\": " << results_40_40.success_rate << ",\n"
       << "  \"success_rate50_100\": " << results_50_100.success_rate << ",\n"
       << "  \"success_rate50_60\": " << results_50_60.success_rate << ",\n"
       << "  \"success_rate50_40\": " << results_50_40.success_rate << "\n"
       << "}}";

    res.set_content(ss.str(), "text/json");

    auto stop     = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(stop - start).count();
    std::cout << "DEBUG: Simulated in " << duration << "ms\n";
}

std::string params_to_string(const httplib::Request& req) {
    std::stringstream debug;
    debug << "[";
    std::string separator;
    for (const auto& [key, value] : req.params) {
        debug << separator << key << "=" << value;
        separator = ",";
    }
    debug << "]";
    return debug.str();
}

std::string vector_to_json(const std::vector<float>& values) {
    std::stringstream ss;

    ss << "[";

    std::string separator;
    for (const auto& value : values) {
        ss << separator << value;
        separator = ",";
    }

    ss << "]";

    return ss.str();
}

// The inputs of the projection of the FI planner. The amounts are changed during the projection.
struct planner_inputs {
    size_t   start_year;
    size_t   start_month;
    bool     couple;
    unsigned life_expectancy;

    float wr;
    float sr;
    float expenses;
    float fi_net_worth;
    float extra_amount;
    float monthly_returns_mut;

    unsigned birth_year_1;
    unsigned birth_year_2;
    unsigned age_1;
    unsigned age_2;
    unsigned death_year_1;
    unsigned death_year_2;

    float income_1;
    float income_2;
    float income_1_rate;
    float income_2_rate;

    float    social_yearly_1;
    float    social_yearly_2;
    unsigned social_year_1;
    unsigned social_year_2;

    float    second_pillar_1_amount;
    float    second_pillar_2_amount;
    float    second_pillar_1_rate;
    float    second_pillar_2_rate;
    unsigned second_pillar_1_year;
    unsigned second_pillar_2_year;

    float    third_pillar_1_1_amount;
    float    third_pillar_2_1_amount;
    unsigned third_pillar_1_1_year;
    unsigned third_pillar_2_1_year;

    // Retire after this number of months, regardless of the net worth
    std::optional<size_t> retirement_months = std::nullopt;
};

struct planner_projection {
    float    fi_number        = 0.0f;
    float    fi_ratio         = 0.0f;
    float    retirement_nw    = 0.0f;
    bool     fi_already       = false;
    bool     fi_reached       = false;
    size_t   months           = 0;
    unsigned retirement_year  = 0;
    unsigned retirement_age_1 = 0;
    unsigned retirement_age_2 = 0;
    unsigned retirement_years = 0;
    unsigned shortfall_year   = 0;

    // The parts of the net worth at the time of retirement, in today's money
    float                          retirement_liquid = 0.0f;
    std::vector<swr::locked_money> retirement_locked;

    std::vector<float> liquidity;
    std::vector<float> net_worth;
};

// Project the net worth, month by month, until the last death
planner_projection project_fi(planner_inputs in) {
    planner_projection out;

    // In today's money. The projection is nominal, so the target must grow with the expenses.
    out.fi_number = in.expenses * (100.0f / in.wr);

    // Estimate of the number of months until retirement
    out.months = 0;

    float liquid   = in.fi_net_worth;
    float illiquid = in.second_pillar_1_amount + in.second_pillar_2_amount + in.third_pillar_1_1_amount + in.third_pillar_2_1_amount;

    float current_nw                = illiquid + liquid;
    float current_withdrawal_amount = in.expenses;

    out.fi_already = !in.retirement_months && current_nw >= out.fi_number;
    bool fi        = out.fi_already;

    // Save the net worth at the time of retirement, in today's money
    auto retire = [&](size_t year, size_t month, float inflation) {
        out.retirement_nw     = current_nw / inflation;
        out.retirement_liquid = liquid / inflation;
        out.retirement_locked.clear();

        auto add_locked = [&](float amount, unsigned withdraw_year) {
            if (withdraw_year <= year) {
                out.retirement_liquid += amount / inflation;
            } else if (amount > 0.0f) {
                // It is accessible after the first month of its year
                out.retirement_locked.push_back({(withdraw_year - year) * 12 - month + 1, amount / inflation});
            }
        };

        add_locked(in.second_pillar_1_amount, in.second_pillar_1_year);
        add_locked(in.second_pillar_2_amount, in.second_pillar_2_year);
        add_locked(in.third_pillar_1_1_amount, in.third_pillar_1_1_year);
        add_locked(in.third_pillar_2_1_amount, in.third_pillar_2_1_year);
    };

    retire(in.start_year, in.start_month, 1.0f);

    // First year during which the liquid net worth is empty while the pillars are still blocked
    out.shortfall_year = 0;

    out.fi_ratio = 100.0f * current_nw / out.fi_number;

    // Maximum for 2027
    float contribution_3a = 7373;

    // The first year is only simulated from the current month
    const float first_year_fraction = (12 - in.start_month) / 12.0f;

    // The 3a is the first part of the savings, up to the maximum. There are no contributions without a 3a.
    auto third_contribution = [&](size_t year, float amount, unsigned withdraw_year, float income) {
        if (amount <= 0.0f || year >= withdraw_year) {
            return 0.0f;
        }

        // TODO Handle multiple 3a
        return std::clamp(income * (in.sr / 100.0f), 0.0f, contribution_3a);
    };

    auto update_second_eom = [&](size_t year, size_t month, bool fi, float& amount, float rate, unsigned withdraw_year, unsigned income, size_t age) {
        if (amount) {
            if (year >= withdraw_year) {
                // Transfer second pillar to liquid net worth
                liquid += amount;
                amount = 0;
            } else {
                if (fi) {
                    // Once we reach FI, the second pillar is transferred to a vested benefits account
                    // So it grows normally but is still illiquid
                    amount *= in.monthly_returns_mut;
                } else {
                    // Traditionally, second pillars only get interest once a year
                    if (year != in.start_year && month == 1) {
                        amount *= 1.0f + (rate / 100.0f) * (year == in.start_year + 1 ? first_year_fraction : 1.0f);
                    }

                    // Monthly contribution based on income

                    const size_t current_age = age + year - in.start_year;

                    if (current_age < 35) {
                        amount += (income / 24.0f) * 0.07f;
                    } else if (current_age < 45) {
                        amount += (income / 24.0f) * 0.10f;
                    } else if (current_age < 55) {
                        amount += (income / 24.0f) * 0.15f;
                    } else {
                        amount += (income / 24.0f) * 0.18f;
                    }
                }

                illiquid += amount;
            }
        }
    };

    auto update_third_eom = [&](size_t year, bool fi, float& amount, unsigned withdraw_year, float income) {
        if (amount) {
            if (year >= withdraw_year) {
                // Transfer third pillar to liquid net worth
                liquid += amount;
                amount = 0;
            } else {
                if (!fi) {
                    amount += third_contribution(year, amount, withdraw_year, income) / 12.0f;
                }

                // We assume that the 3a is invested the same as the portfolio
                amount *= in.monthly_returns_mut;

                illiquid += amount;
            }
        }
    };

    size_t end_year = in.start_year + (in.life_expectancy - in.age_1);

    if (in.couple) {
        end_year = in.start_year + (in.life_expectancy - std::min(in.age_1, in.age_2));
    }

    for (size_t year = in.start_year; year < end_year; ++year) {
        out.liquidity.emplace_back(liquid);
        out.net_worth.emplace_back(current_nw);

        // Compute the liquid net worth

        for (size_t month = year == in.start_year ? in.start_month : 0; month < 12; ++month) {
            const float inflation = current_withdrawal_amount / in.expenses;

            const bool keep_working = in.retirement_months ? out.months < *in.retirement_months : current_nw < out.fi_number * inflation;

            if (!fi && keep_working) {
                // The savings that do not go to the 3a are invested in the portfolio
                liquid += (in.income_1 * (in.sr / 100.0f) - third_contribution(year, in.third_pillar_1_1_amount, in.third_pillar_1_1_year, in.income_1)) / 12.0f;
                liquid += (in.income_2 * (in.sr / 100.0f) - third_contribution(year, in.third_pillar_2_1_amount, in.third_pillar_2_1_year, in.income_2)) / 12.0f;

                ++out.months; // One more month to reach FI
            } else {
                if (!fi) {
                    retire(year, month, inflation);
                }

                fi = true;

                // There are two cases based on social security

                auto withdrawal = current_withdrawal_amount / 12.0f;
                if (year >= in.social_year_1 && year <= in.death_year_1) {
                    withdrawal -= inflation * in.social_yearly_1 / 12.0f;
                }
                if (year >= in.social_year_2 && year <= in.death_year_2) {
                    withdrawal -= inflation * in.social_yearly_2 / 12.0f;
                }

                withdrawal -= inflation * in.extra_amount;

                liquid -= withdrawal;
            }

            liquid *= in.monthly_returns_mut;

            illiquid = 0;
            update_second_eom(year, month, fi, in.second_pillar_1_amount, in.second_pillar_1_rate, in.second_pillar_1_year, in.income_1, in.age_1);
            update_second_eom(year, month, fi, in.second_pillar_2_amount, in.second_pillar_2_rate, in.second_pillar_2_year, in.income_2, in.age_2);
            update_third_eom(year, fi, in.third_pillar_1_1_amount, in.third_pillar_1_1_year, in.income_1);
            update_third_eom(year, fi, in.third_pillar_2_1_amount, in.third_pillar_2_1_year, in.income_2);

            current_nw = liquid + illiquid;

            if (fi && !out.shortfall_year && liquid < 0.0f && illiquid > 0.0f) {
                out.shortfall_year = year;
            }
        }

        const float year_fraction = year == in.start_year ? first_year_fraction : 1.0f;

        current_withdrawal_amount *= std::powf(1.01f, year_fraction); // Adjust for inflation

        // Grow the income
        in.income_1 *= std::powf(1.0f + in.income_1_rate / 100.0f, year_fraction);
        in.income_2 *= std::powf(1.0f + in.income_2_rate / 100.0f, year_fraction);

        // The maximum is adapted with the AHV pensions, on odd years
        if (year % 2 == 0) {
            contribution_3a += 120;
        }
    }

    out.retirement_year  = in.start_year + (in.start_month + out.months) / 12;
    out.retirement_age_1 = out.retirement_year - in.birth_year_1;
    out.retirement_age_2 = in.couple ? out.retirement_year - in.birth_year_2 : 0;

    // Retirement lasts until the last death, a person can already be dead at this point
    out.retirement_years = end_year > out.retirement_year ? end_year - out.retirement_year : 0;

    // It is possible to never reach FI
    out.fi_reached = fi && out.retirement_years > 0;

    return out;
}

// The months are the total until FI, to compare with the main projection
std::string alternative_to_json(const planner_projection& projection) {
    return std::format(R"("fi_reached": {}, "total_months": {}, "retirement_year": {}, "shortfall_year": {})",
                       projection.fi_reached,
                       projection.months,
                       projection.retirement_year,
                       projection.shortfall_year);
}

// Everything that does not depend on the retirement date
swr::scenario planner_scenario(const std::vector<swr::allocation>& portfolio) {
    swr::scenario scenario;

    // Don't run for too long
    scenario.timeout_msecs = 200;

    // Only the success rate is used
    scenario.light_mode = true;

    // For now cannot be configured
    scenario.rebalance          = swr::Rebalancing::YEARLY;
    scenario.withdraw_frequency = 12;
    scenario.threshold          = 0.0f;
    scenario.start_year         = 1871;
    scenario.end_year           = 2025;

    // Some assets do not have data for the entire period
    scenario.strict_validation = false;

    scenario.portfolio      = portfolio;
    scenario.values         = swr::load_values(portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, "us_inflation");
    prepare_exchange_rates(scenario, "usd");

    return scenario;
}

// Simulate the retirement of the projection with historical data
swr::results planner_simulation(swr::scenario scenario, const planner_inputs& inputs, const planner_projection& projection) {
    // Nothing can be withdrawn
    if (projection.retirement_liquid <= 0.0f) {
        return {};
    }

    // Everything is in today's money. What is withdrawn is the expenses, regardless of the net worth.
    scenario.initial_value = projection.retirement_liquid;
    scenario.wr            = 100.0f * inputs.expenses / projection.retirement_liquid;
    scenario.locked        = projection.retirement_locked;
    scenario.years         = projection.retirement_years;

    // Enable social security for each person, if configured
    auto add_pension = [&](float amount, unsigned social_year, unsigned death_year) {
        if (amount > 0.0f && death_year >= projection.retirement_year) {
            const size_t delay = social_year > projection.retirement_year ? social_year - projection.retirement_year : 0;
            scenario.pensions.push_back({delay, death_year - projection.retirement_year + 1, amount});
        }
    };

    add_pension(inputs.social_yearly_1, inputs.social_year_1, inputs.death_year_1);
    add_pension(inputs.social_yearly_2, inputs.social_year_2, inputs.death_year_2);

    // The extra income is also indexed, for the entire retirement (simulation expects yearly, API expects monthly)
    if (inputs.extra_amount > 0.0f) {
        scenario.pensions.push_back({0, projection.retirement_years, 12.0f * inputs.extra_amount});
    }

    return simulation(scenario);
}

struct planner_target {
    bool               error        = false;
    bool               reached      = false;
    float              success_rate = 0.0f; // The best one if the target is not reached
    planner_projection projection;
};

// Find the earliest month of retirement with at least the given chance of success
planner_target find_target_success(const swr::scenario& scenario, const planner_inputs& inputs, float target_success) {
    planner_target target;

    // Return true if the target is reached
    auto test = [&](size_t months) {
        auto in              = inputs;
        in.retirement_months = months;

        auto projection = project_fi(in);

        if (!projection.fi_reached) {
            return false;
        }

        const auto results = planner_simulation(scenario, in, projection);

        if (results.error) {
            target.error = true;
            return false;
        }

        const bool reached = results.success_rate >= target_success;

        if (reached || (!target.reached && results.success_rate > target.success_rate)) {
            target.reached      = reached;
            target.success_rate = results.success_rate;
            target.projection   = std::move(projection);
        }

        return reached;
    };

    const unsigned youngest = inputs.couple ? std::min(inputs.age_1, inputs.age_2) : inputs.age_1;
    const size_t   years    = inputs.life_expectancy - youngest;

    // Working for longer is not always better, for instance with debts, so each year must be tested.
    // Inside a year, the duration of the retirement is the same, so the last month is normally the best one.
    // With very low returns, this can miss a slightly earlier month, but testing each month would be much slower.

    for (size_t year = 0; year < years && !target.error; ++year) {
        size_t first = year ? year * 12 - inputs.start_month : 0;
        size_t last  = (year + 1) * 12 - inputs.start_month - 1;

        if (!test(last)) {
            continue;
        }

        while (first < last && !target.error) {
            const size_t middle = (first + last) / 2;

            if (test(middle)) {
                last = middle;
            } else {
                first = middle + 1;
            }
        }

        break;
    }

    return target;
}

// Without the result if it cannot be computed, since the rest of the response is still valid
std::string target_success_to_json(const planner_target& target, const planner_inputs& inputs, float target_success) {
    if (target.error) {
        return "";
    }

    const auto& projection = target.projection;

    return std::format(
            ",\n  \"target_success\": {{ \"target\": {:.2f}, \"reached\": {}, \"success_rate\": {:.2f}, \"wr\": {:.2f}, \"total_months\": {}, "
            "\"retirement_year\": {}, \"retirement_age_1\": {}, \"retirement_age_2\": {} }}",
            target_success,
            target.reached,
            target.success_rate,
            projection.retirement_nw > 0.0f ? 100.0f * inputs.expenses / projection.retirement_nw : 0.0f,
            projection.months,
            projection.retirement_year,
            projection.retirement_age_1,
            projection.retirement_age_2);
}

void server_fi_planner_api(const httplib::Request& req, httplib::Response& res) {
    if (!check_parameters(req,
                          res,
                          {"birth_year_1",
                           "life_expectancy",
                           "expenses",
                           "income_1",
                           "wr",
                           "sr",
                           "nw",
                           "portfolio",
                           "social_age",
                           "social_amount_1",
                           "extra_amount",
                           "returns"})) {
        return;
    }

    if (!check_parameters(req,
                          res,
                          {"situation",
                           "income_2",
                           "birth_year_2",
                           "social_amount_2",
                           "second_pillar_1_amount",
                           "second_pillar_1_age",
                           "second_pillar_1_rate",
                           "second_pillar_2_amount",
                           "second_pillar_2_age",
                           "second_pillar_2_rate",
                           "third_pillar_1_1_amount",
                           "third_pillar_1_1_age",
                           "third_pillar_2_1_amount",
                           "third_pillar_2_1_age"})) {
        return;
    }

    if (req.get_param_value("situation") != "single" && req.get_param_value("situation") != "couple") {
        set_error(res, "There is something wrong with the situation parameter");
        return;
    }

    std::cout << "DEBUG: FI Planner Request " << params_to_string(req) << "\n";

    auto start = std::chrono::high_resolution_clock::now();

    const std::chrono::time_point     now{std::chrono::system_clock::now()};
    const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(now)};

    const unsigned start_year  = static_cast<unsigned>(static_cast<int>(ymd.year()));
    const size_t   start_month = static_cast<unsigned>(ymd.month()) - 1; // The months before are already in the past

    // Prepare the outputs
    bool        error = false;
    std::string message;

    number_reader params{req, {}};

    // Parse the global parameters
    const float    wr                 = params.number("wr", 0.01, 100);
    const unsigned life_expectancy    = params.integer("life_expectancy", 1, 150);
    const float    sr                 = params.number("sr", -100, 100);
    const float    expenses           = params.number("expenses", 1, max_amount);
    const float    fi_net_worth       = params.number("nw", -max_amount, max_amount);
    const auto     portfolio_str      = req.get_param_value("portfolio");
    const auto     portfolio          = parse_valid_portfolio(portfolio_str);
    const float    returns_percentile = params.number("returns", 0, 100);
    const unsigned social_age         = params.integer("social_age", 0, 150);
    const float    extra_amount       = params.number("extra_amount", -max_amount, max_amount);
    const float    target_success     = req.has_param("target_success") ? params.number("target_success", 1, 100) : 95.0f;

    // Parse the parameters per person
    float          income_1      = params.number("income_1", 0, max_amount);
    float          income_2      = params.number("income_2", 0, max_amount);
    const unsigned birth_year_1  = params.integer("birth_year_1", 0, 9999);
    const unsigned birth_year_2  = params.integer("birth_year_2", 0, 9999);
    const float    income_1_rate = params.number("income_1_rate", -100, 100);
    const float    income_2_rate = params.number("income_2_rate", -100, 100);

    const float social_amount_1 = params.number("social_amount_1", -max_amount, max_amount);
    float       social_amount_2 = params.number("social_amount_2", -max_amount, max_amount);

    // The following computations need valid ages
    if (!params.valid()) {
        set_error(res, params.error);
        return;
    }

    const std::string situation = req.get_param_value("situation");

    if (birth_year_1 >= start_year) {
        set_error(res, "There is something wrong with a birth year (too high)");
        return;
    }

    if (situation == "couple" && birth_year_2 >= start_year) {
        set_error(res, "There is something wrong with a birth year (too high)");
        return;
    }

    const unsigned age_1 = start_year - birth_year_1;
    const unsigned age_2 = start_year - birth_year_2;

    const unsigned death_year_1 = start_year + (life_expectancy - age_1);
    const unsigned death_year_2 = start_year + (life_expectancy - age_2);

    const unsigned social_year_1 = social_age > age_1 ? start_year + (social_age - age_1) : start_year;
    const unsigned social_year_2 = social_age > age_2 ? start_year + (social_age - age_2) : start_year;

    if (age_1 >= life_expectancy) {
        set_error(res, "There is something wrong with a birth year (age too high)");
        return;
    }

    if (situation == "couple" && age_2 >= life_expectancy) {
        set_error(res, "There is something wrong with a birth year (age too high)");
        return;
    }

    float          second_pillar_1_amount = params.number("second_pillar_1_amount", 0, max_amount);
    const unsigned second_pillar_1_age    = params.integer("second_pillar_1_age", 0, 150);
    const float    second_pillar_1_rate   = params.number("second_pillar_1_rate", -100, 100);
    const unsigned second_pillar_1_year   = second_pillar_1_age > age_1 ? start_year + (second_pillar_1_age - age_1) : start_year;

    float          second_pillar_2_amount = params.number("second_pillar_2_amount", 0, max_amount);
    const unsigned second_pillar_2_age    = params.integer("second_pillar_2_age", 0, 150);
    const float    second_pillar_2_rate   = params.number("second_pillar_2_rate", -100, 100);
    const unsigned second_pillar_2_year   = second_pillar_2_age > age_2 ? start_year + (second_pillar_2_age - age_2) : start_year;

    float          third_pillar_1_1_amount = params.number("third_pillar_1_1_amount", 0, max_amount);
    const unsigned third_pillar_1_1_age    = params.integer("third_pillar_1_1_age", 0, 150);
    const unsigned third_pillar_1_1_year   = third_pillar_1_1_age > age_1 ? start_year + (third_pillar_1_1_age - age_1) : start_year;

    float          third_pillar_2_1_amount = params.number("third_pillar_2_1_amount", 0, max_amount);
    const unsigned third_pillar_2_1_age    = params.integer("third_pillar_2_1_age", 0, 150);
    const unsigned third_pillar_2_1_year   = third_pillar_2_1_age > age_2 ? start_year + (third_pillar_2_1_age - age_2) : start_year;

    if (!params.valid()) {
        set_error(res, params.error);
        return;
    }

    if (portfolio.empty()) {
        set_error(res, "Invalid portfolio");
        return;
    }

    // Compute yearly and monthly returns based on CAGR returns
    auto cagr_returns = swr::to_cagr_returns(portfolio, 20);

    if (cagr_returns.empty()) {
        set_error(res, "Not enough historical data for this portfolio");
        return;
    }

    auto to_returns = [&](float percentile) {
        constexpr float factor = 75.0f;
        return factor * swr::percentile(cagr_returns, percentile);
    };

    // Geometric computation of the monthly returns
    auto to_monthly_returns_mut = [](float yearly_returns) {
        const float monthly_returns = std::powf(1.0f + yearly_returns / 100.0f, 1.0f / 12.0f) - 1.0f;
        return 1.0f + monthly_returns;
    };

    const float returns             = to_returns(returns_percentile);
    const float monthly_returns_mut = to_monthly_returns_mut(returns);

    // When single, we need to zero out some values
    if (situation == "single") {
        income_2                = 0;
        social_amount_2         = 0;
        second_pillar_2_amount  = 0;
        third_pillar_2_1_amount = 0;
    }

    const planner_inputs inputs{
            .start_year              = start_year,
            .start_month             = start_month,
            .couple                  = situation == "couple",
            .life_expectancy         = life_expectancy,
            .wr                      = wr,
            .sr                      = sr,
            .expenses                = expenses,
            .fi_net_worth            = fi_net_worth,
            .extra_amount            = extra_amount,
            .monthly_returns_mut     = monthly_returns_mut,
            .birth_year_1            = birth_year_1,
            .birth_year_2            = birth_year_2,
            .age_1                   = age_1,
            .age_2                   = age_2,
            .death_year_1            = death_year_1,
            .death_year_2            = death_year_2,
            .income_1                = income_1,
            .income_2                = income_2,
            .income_1_rate           = income_1_rate,
            .income_2_rate           = income_2_rate,
            .social_yearly_1         = 13.0f * social_amount_1, // Expected AHV: 13 monthly payments per year since 2026
            .social_yearly_2         = 13.0f * social_amount_2,
            .social_year_1           = social_year_1,
            .social_year_2           = social_year_2,
            .second_pillar_1_amount  = second_pillar_1_amount,
            .second_pillar_2_amount  = second_pillar_2_amount,
            .second_pillar_1_rate    = second_pillar_1_rate,
            .second_pillar_2_rate    = second_pillar_2_rate,
            .second_pillar_1_year    = second_pillar_1_year,
            .second_pillar_2_year    = second_pillar_2_year,
            .third_pillar_1_1_amount = third_pillar_1_1_amount,
            .third_pillar_2_1_amount = third_pillar_2_1_amount,
            .third_pillar_1_1_year   = third_pillar_1_1_year,
            .third_pillar_2_1_year   = third_pillar_2_1_year,
    };

    const auto projection = project_fi(inputs);

    // What would help to reach FI earlier: saving 5% more of the income, or spending 5000 less per year in retirement

    auto more_savings = inputs;
    more_savings.sr   = std::min(sr + 5.0f, 100.0f);

    auto less_expenses     = inputs;
    less_expenses.expenses = expenses > 5000.0f ? expenses - 5000.0f : expenses;

    const auto more_savings_projection  = project_fi(more_savings);
    const auto less_expenses_projection = project_fi(less_expenses);

    // The result depends a lot on the returns, so also compute a range

    const float pessimistic_returns = to_returns(30);
    const float optimistic_returns  = to_returns(70);

    auto pessimistic                = inputs;
    pessimistic.monthly_returns_mut = to_monthly_returns_mut(pessimistic_returns);

    auto optimistic                = inputs;
    optimistic.monthly_returns_mut = to_monthly_returns_mut(optimistic_returns);

    const auto pessimistic_projection = project_fi(pessimistic);
    const auto optimistic_projection  = project_fi(optimistic);

    // These are not errors, the projection is still valid
    if (!projection.fi_reached) {
        message = "You will not reach Financial Independence within your life expectancy.";
    } else if (projection.shortfall_year) {
        message = std::format("Your liquid net worth would be empty in {}, before you can withdraw all your pillars.", projection.shortfall_year);
    }

    // Run the scenario through historical data to assess success rate

    const auto base_scenario = planner_scenario(portfolio);

    float success_rate = 0.0f;

    if (projection.fi_reached) {
        const auto results = planner_simulation(base_scenario, inputs, projection);

        if (results.error) {
            error   = true;
            message = results.message;
            std::cout << "ERROR: Simulation error: " << message << "\n";
        }

        success_rate = results.success_rate;
    }

    // Find the earliest retirement with the chosen chance of success, regardless of the withdrawal rate

    const auto target = find_target_success(base_scenario, inputs, target_success);

    std::stringstream ss;

    ss << std::fixed << std::setprecision(2);

    ss << "{ \"results\": {\n"
       << R"(  "message": ")" << message << "\",\n"
       << "  \"error\": " << (error ? "true" : "false") << ",\n"
       << "  \"separated\": true,\n"
       << "  \"fi\": " << (projection.fi_already ? "true" : "false") << ",\n"
       << "  \"fi_reached\": " << (projection.fi_reached ? "true" : "false") << ",\n"
       << "  \"fi_ratio\": " << projection.fi_ratio << ",\n"
       << "  \"shortfall_year\": " << projection.shortfall_year << ",\n"
       << "  \"fi_number\": " << std::setprecision(2) << std::fixed << projection.fi_number << ",\n"
       << "  \"years\": " << projection.months / 12 << ",\n"
       << "  \"months\": " << projection.months % 12 << ",\n"
       << "  \"retirement_year\": " << projection.retirement_year << ",\n"
       << "  \"retirement_age\": " << projection.retirement_age_1 << ",\n" // TODO Remove later
       << "  \"retirement_age_1\": " << projection.retirement_age_1 << ",\n"
       << "  \"retirement_age_2\": " << projection.retirement_age_2 << ",\n"
       << "  \"retirement_years\": " << projection.retirement_years << ",\n"
       << "  \"success_rate\": " << success_rate << ",\n"
       << "  \"returns\": " << returns << ",\n"
       << "  \"liquidity\": " << vector_to_json(projection.liquidity) << ",\n"
       << "  \"net_worth\": " << vector_to_json(projection.net_worth) << ",\n"
       << "  \"more_savings\": { \"sr\": " << more_savings.sr << ", " << alternative_to_json(more_savings_projection) << " },\n"
       << "  \"less_expenses\": { \"expenses\": " << less_expenses.expenses << ", " << alternative_to_json(less_expenses_projection) << " },\n"
       << "  \"pessimistic\": { \"returns\": " << pessimistic_returns << ", " << alternative_to_json(pessimistic_projection) << " },\n"
       << "  \"optimistic\": { \"returns\": " << optimistic_returns << ", " << alternative_to_json(optimistic_projection) << " }"
       << target_success_to_json(target, inputs, target_success) << "\n"
       << "}}";

    res.set_content(ss.str(), "text/json");

    auto stop     = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(stop - start).count();
    std::cout << "DEBUG: Simulated in " << duration << "ms\n";
}

} // namespace

void swr::register_api(httplib::Server& server) {
    server.Get("/api/simple", &server_simple_api);
    server.Get("/api/retirement", &server_retirement_api);
    server.Get("/api/fi_planner", &server_fi_planner_api);
}

int swr::server(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        std::cout << "Not enough arguments for server\n";
        return 1;
    }

    const std::string& listen = args[1];
    const auto         port   = atoi(args[2].c_str());

    httplib::Server server;

    register_api(server);

    install_signal_handler();

    server_ptr = &server;
    std::cout << "Server is starting to listen on " << listen << ":" << port << "\n";
    server.listen(listen, port);
    std::cout << "Server has exited\n";

    return 0;
}
