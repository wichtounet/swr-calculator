//=======================================================================G
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <format>
#include <string>
#include <iostream>
#include <string_view>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <cmath>

#include "data.hpp"
#include "portfolio.hpp"
#include "simulation.hpp"
#include "utils.hpp"
#include "server.hpp"
#include "scenarios.hpp"
#include "graph.hpp"

#include "cpp_utils/parallel.hpp"
#include "cpp_utils/thread_pool.hpp"

namespace {

void print_general_help() {
    std::cout
            << "\nSafe Withdrawal Rate (SWR) Calculator - Command Line Tool\n"
            << "-------------------------------------------------------\n\n"
            << "Usage:\n"
            << "  swr_calculator <command> [arguments]\n\n"
            << "Available Commands:\n\n"

            << "1. fixed\n"
            << "   Analyze a fixed withdrawal rate over a historical period.\n"
            << "   Usage:\n"
            << "     swr_calculator fixed <withdrawal_rate> <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [final_threshold]\n"
            << "   Example:\n"
            << "     swr_calculator fixed 4 30 1871 2024 \"us_stocks:100;\" us_inflation 0.1 5\n\n"

            << "2. swr\n"
            << "   Find the safe withdrawal rate that meets a success rate limit.\n"
            << "   Usage:\n"
            << "     swr_calculator swr <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [success_rate_limit]\n"
            << "   Example:\n"
            << "     swr_calculator swr 30 1871 2024 \"us_stocks:100;\" us_inflation 0.1 95\n\n"

            << "3. multiple_wr\n"
            << "   Analyze multiple withdrawal rates with rebalancing strategies.\n"
            << "   Usage:\n"
            << "     swr_calculator multiple_wr <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> <rebalance_strategy>\n"
            << "   Example:\n"
            << "     swr_calculator multiple_wr 30 1871 2024 \"us_stocks:70;us_bonds:30;\" us_inflation annual\n\n"

            << "4. withdraw_frequency\n"
            << "   Analyze different withdrawal frequencies.\n"
            << "   Usage:\n"
            << "     swr_calculator withdraw_frequency <withdrawal_rate> <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [portfolio_adjustment]\n"
            << "   Example:\n"
            << "     swr_calculator withdraw_frequency 4 30 1871 2024 \"us_stocks:70;us_bonds:30;\" us_inflation 0.1 25\n\n"

            << "5. frequency\n"
            << "   Analyze portfolio performance with different withdrawal frequencies and contributions.\n"
            << "   Usage:\n"
            << "     swr_calculator frequency <start_year> <end_year> <years> <withdraw_frequency> <monthly_contribution>\n"
            << "   Example:\n"
            << "     swr_calculator frequency 1871 2024 30 12 500\n\n"

            << "General Help:\n"
            << "  Use 'swr_calculator help' to display this help message.\n"
            << "  For detailed help on a specific command, provide incorrect arguments to trigger command-specific help.\n"
            << "\n";
}

void print_fixed_help() {
    std::cout << "\nUsage:\n"
              << "  swr_calculator fixed <withdrawal_rate> <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [final_threshold]\n\n"
              << "Arguments:\n"
              << "  fixed               Mode for fixed withdrawal rate analysis.\n"
              << "  <withdrawal_rate>   Annual withdrawal rate percentage (e.g., 4 for 4%).\n"
              << "  <years>            Number of years for retirement duration (e.g., 30).\n"
              << "  <start_year>       Start year of historical analysis (e.g., 1871).\n"
              << "  <end_year>         End year of historical analysis (e.g., 2024).\n"
              << "  <portfolio>        Asset allocation in the format \"asset:percentage;\" (e.g., \"us_stocks:100;\").\n"
              << "  <inflation_data>   Inflation dataset to adjust for inflation (e.g., us_inflation).\n"
              << "  [fees]             (Optional) Total Expense Ratio (TER) as a percentage (default: 0%).\n"
              << "  [final_threshold]  (Optional) Final portfolio threshold as a percentage (default: 0%).\n\n"
              << "Example:\n"
              << "  swr_calculator fixed 4 30 1871 2024 \"us_stocks:100;\" us_inflation\n"
              << "\n";
}

void print_swr_help() {
    std::cout << "\nUsage:\n"
              << "  swr_calculator swr <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [success_rate_limit]\n\n"
              << "Arguments:\n"
              << "  swr                 Mode for safe withdrawal rate (SWR) discovery.\n"
              << "  <years>            Number of years for retirement duration (e.g., 30).\n"
              << "  <start_year>       Start year of historical analysis (e.g., 1871).\n"
              << "  <end_year>         End year of historical analysis (e.g., 2024).\n"
              << "  <portfolio>        Asset allocation in the format \"asset:percentage;\" (e.g., \"us_stocks:100;\").\n"
              << "  <inflation_data>   Inflation dataset to adjust for inflation (e.g., us_inflation).\n"
              << "  [fees]             (Optional) Total Expense Ratio (TER) as a percentage (default: 0%).\n"
              << "  [success_rate_limit] (Optional) Desired success rate limit as a percentage (default: 95%).\n\n"
              << "Example:\n"
              << "  swr_calculator swr 30 1871 2024 \"us_stocks:100;\" us_inflation 0.1 95\n"
              << "\n";
}

void print_multiple_wr_help() {
    std::cout << "\nUsage:\n"
              << "  swr_calculator multiple_wr <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> <rebalance_strategy>\n\n"
              << "Arguments:\n"
              << "  multiple_wr         Mode for analyzing multiple withdrawal rates with rebalancing strategies.\n"
              << "  <years>            Number of years for retirement duration (e.g., 30).\n"
              << "  <start_year>       Start year of historical analysis (e.g., 1871).\n"
              << "  <end_year>         End year of historical analysis (e.g., 2024).\n"
              << "  <portfolio>        Asset allocation in the format \"asset:percentage;\" (e.g., \"us_stocks:70;us_bonds:30;\").\n"
              << "  <inflation_data>   Inflation dataset to adjust for inflation (e.g., us_inflation).\n"
              << "  <rebalance_strategy> Strategy for rebalancing (e.g., 'annual', 'none').\n\n"
              << "Example:\n"
              << "  swr_calculator multiple_wr 30 1871 2024 \"us_stocks:70;us_bonds:30;\" us_inflation annual\n"
              << "\n";
}

void print_withdraw_frequency_help() {
    std::cout
            << "\nUsage:\n"
            << "  swr_calculator withdraw_frequency <withdrawal_rate> <years> <start_year> <end_year> \"<portfolio>\" <inflation_data> [fees] [portfolio_adjustment]\n\n"
            << "Arguments:\n"
            << "  withdraw_frequency  Mode to analyze different withdrawal frequencies.\n"
            << "  <withdrawal_rate>   Annual withdrawal rate percentage (e.g., 4 for 4%).\n"
            << "  <years>            Number of years for retirement duration (e.g., 30).\n"
            << "  <start_year>       Start year of historical analysis (e.g., 1871).\n"
            << "  <end_year>         End year of historical analysis (e.g., 2024).\n"
            << "  <portfolio>        Asset allocation in the format \"asset:percentage;\" (e.g., \"us_stocks:70;us_bonds:30;\").\n"
            << "  <inflation_data>   Inflation dataset for adjusting withdrawals (e.g., us_inflation).\n"
            << "  [fees]             (Optional) Total Expense Ratio (TER) as a percentage (default: 0%).\n"
            << "  [portfolio_adjustment] (Optional) Adjustment factor for the portfolio in percentage (default: 20%).\n\n"
            << "Example:\n"
            << "  swr_calculator withdraw_frequency 4 30 1871 2024 \"us_stocks:70;us_bonds:30;\" us_inflation 0.1 25\n"
            << "\n";
}

void print_frequency_help() {
    std::cout << "\nUsage:\n"
              << "  swr_calculator frequency <start_year> <end_year> <years> <withdraw_frequency> <monthly_contribution>\n\n"
              << "Arguments:\n"
              << "  frequency           Mode for analyzing different withdrawal frequencies with contributions.\n"
              << "  <start_year>       Start year of historical analysis (e.g., 1871).\n"
              << "  <end_year>         End year of historical analysis (e.g., 2024).\n"
              << "  <years>            Number of years for retirement duration (e.g., 30).\n"
              << "  <withdraw_frequency> Frequency of withdrawals (e.g., 1 for yearly, 12 for monthly).\n"
              << "  <monthly_contribution> Monthly contribution amount (e.g., 500).\n\n"
              << "Example:\n"
              << "  swr_calculator frequency 1871 2024 30 12 500\n"
              << "\n";
}

int fixed_scenario(const std::vector<std::string>& args, swr::Simulation method) {
    if (args.size() < 7) {
        std::cout << "Error: Not enough arguments for the 'fixed' command.\n";
        print_fixed_help();
        return 1;
    }

    swr::scenario scenario;
    scenario.simulation = method;

    scenario.wr           = atof(args[1].c_str());
    scenario.years        = atoi(args[2].c_str());
    scenario.start_year   = atoi(args[3].c_str());
    scenario.end_year     = atoi(args[4].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[5], false);
    const auto& inflation = args[6];

    if (args.size() > 7) {
        scenario.fees = atof(args[7].c_str()) / 100.0f;
    }

    if (args.size() > 8) {
        scenario.final_threshold = atof(args[8].c_str()) / 100.0f;
    }

    swr::normalize_portfolio(scenario.portfolio);

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    std::cout << "Withdrawal Rate (WR): " << scenario.wr << "%\n"
              << "     Number of years: " << scenario.years << "\n"
              << "               Start: " << scenario.start_year << "\n"
              << "                 End: " << scenario.end_year << "\n"
              << "                 TER: " << 100.0f * scenario.fees << "%\n"
              << "           Inflation: " << inflation << "\n"
              << "           Portfolio: \n";

    for (auto& position : scenario.portfolio) {
        std::cout << "             " << position.asset << ": " << position.allocation << "%\n";
    }

    if (!swr::prepare_exchange_rates(scenario, "usd")) {
        std::cout << "Error with exchange rates\n";
        return 1;
    }

    scenario.strict_validation = false;

    auto printer = [&scenario](const std::string& message, const auto& results) {
        std::cout << "     Success Rate (" << message << "): (" << results.successes << "/" << (results.failures + results.successes) << ") "
                  << results.success_rate << " [" << results.tv.average << ":" << results.tv.median << ":" << results.tv.worst << ":" << results.tv.best
                  << "]\n";

        if (results.failures) {
            std::cout << "         Worst duration: " << results.worst_duration << " months (" << results.worst_starting_month << "/"
                      << results.worst_starting_year << ")\n";
        } else {
            std::cout << "         Worst duration: " << scenario.years * 12 << " months\n";
        }

        std::cout << "         Worst result: " << results.tv.worst << " (" << results.tv.worst_month << "/" << results.tv.worst_year << ")\n"
                  << "          Best result: " << results.tv.best << " (" << results.tv.best_month << "/" << results.tv.best_year << ")\n"

                  << "         Highest Eff. WR: " << results.highest_eff_wr << "% (" << results.highest_eff_wr_start_month << "/"
                  << results.highest_eff_wr_start_year << "->" << results.highest_eff_wr_year << ")\n"
                  << "          Lowest Eff. WR: " << results.lowest_eff_wr << "% (" << results.lowest_eff_wr_start_month << "/"
                  << results.lowest_eff_wr_start_year << "->" << results.lowest_eff_wr_year << ")\n";
    };

    auto start = std::chrono::high_resolution_clock::now();

    scenario.withdraw_frequency = 12;

    auto yearly_results = swr::simulation(scenario);

    if (!yearly_results.message.empty()) {
        std::cout << yearly_results.message << "\n";
    }

    if (yearly_results.error) {
        return 1;
    }

    printer("Yearly", yearly_results);

    scenario.withdraw_frequency = 1;
    auto monthly_results        = swr::simulation(scenario);

    if (!monthly_results.message.empty()) {
        std::cout << monthly_results.message << "\n";
    }

    if (monthly_results.error) {
        return 1;
    }

    printer("Monthly", monthly_results);

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    return 0;
}

int single_swr_scenario(const std::vector<std::string>& args) {
    if (args.size() < 6) {
        std::cout << "Error: Not enough arguments for the 'swr' command.\n";
        print_swr_help();
        return 1;
    }

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];

    if (args.size() > 6) {
        scenario.fees = atof(args[6].c_str()) / 100.0f;
    }

    float limit = 95.0f;
    if (args.size() > 7) {
        limit = atof(args[7].c_str());
    }

    swr::normalize_portfolio(scenario.portfolio);

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    for (auto& position : scenario.portfolio) {
        std::cout << "             " << position.asset << ": " << position.allocation << "%\n";
    }

    auto start = std::chrono::high_resolution_clock::now();

    scenario.withdraw_frequency = 1;

    float        best_wr = 0.0f;
    swr::results best_results;

    for (float wr = 6.0f; wr >= 2.0f; wr -= 0.01f) {
        scenario.wr = wr;

        auto results = swr::simulation(scenario);

        if (!results.message.empty()) {
            std::cout << results.message << "\n";
        }

        if (results.error) {
            return 1;
        }

        if (results.success_rate > limit) {
            best_results = results;
            best_wr      = wr;
            break;
        }
    }

    std::cout << "WR: " << best_wr << "(" << best_results.success_rate << ")\n";

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    return 0;
}

int multiple_swr_scenario(const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Error: Not enough arguments for the 'multiple_wr' command.\n";
        print_multiple_wr_help();
        return 1;
    }

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    std::cout << "     Number of years: " << scenario.years << "\n"
              << "           Rebalance: " << scenario.rebalance << "\n"
              << "               Start: " << scenario.start_year << "\n"
              << "                 End: " << scenario.end_year << "\n";

    auto start = std::chrono::high_resolution_clock::now();

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += 5) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            swr::multiple_wr(scenario);
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);
        swr::multiple_wr(scenario);
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    return 0;
}

int withdraw_frequency_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Error: Not enough arguments for the 'withdraw_frequency' command.\n";
        print_withdraw_frequency_help();
        return 1;
    }

    const bool graph = command == "withdraw_frequency_graph";

    swr::scenario scenario;

    scenario.wr           = atof(args[1].c_str());
    scenario.years        = atoi(args[2].c_str());
    scenario.start_year   = atoi(args[3].c_str());
    scenario.end_year     = atoi(args[4].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[5], true);
    const auto& inflation = args[6];

    if (args.size() > 7) {
        scenario.fees = atof(args[7].c_str()) / 100.0f;
    }

    float portfolio_add = 20;
    if (args.size() > 8) {
        portfolio_add = atof(args[8].c_str());
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    std::cout << "Withdrawal Rate (WR): " << scenario.wr << "%\n"
              << "     Number of years: " << scenario.years << "\n"
              << "               Start: " << scenario.start_year << "\n"
              << "                 End: " << scenario.end_year << "\n"
              << "                 TER: " << 100.0f * scenario.fees << "%\n\n";

    auto start = std::chrono::high_resolution_clock::now();

    swr::Graph g(graph);
    g.xtitle_ = "Withdrawal Frequency (months)";
    g.title_  = std::format("Withdrawal Frequency - {} Years - {}% Withdrawal Rate", scenario.years, args[1]);

    swr::Graph duration_g(graph, "Worst Duration (months)");
    duration_g.xtitle_ = "Withdrawal Frequency (months)";
    duration_g.title_  = std::format("Withdrawal Frequency And Worst Duration - {} Years - {}% WR", scenario.years, args[1]);

    if (!g.enabled_) {
        std::cout << "portfolio;";
        for (size_t f = 1; f <= 24; ++f) {
            std::cout << f << ";";
        }
        std::cout << "\n";
    }

    swr::prepare_exchange_rates(scenario, "usd");

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            g.add_legend(swr::portfolio_to_string(scenario, true));
            duration_g.add_legend(swr::portfolio_to_string(scenario, true));

            std::map<float, float> g_results;
            std::map<float, float> duration_g_results;

            if (!g.enabled_) {
                for (auto& position : scenario.portfolio) {
                    if (position.allocation > 0) {
                        std::cout << position.allocation << "% " << position.asset << " ";
                    }
                }
            }

            for (size_t f = 1; f <= 24; ++f) {
                scenario.withdraw_frequency = f;

                auto results = swr::simulation(scenario);

                if (!results.message.empty()) {
                    std::cout << results.message << "\n";
                }

                if (results.error) {
                    return 1;
                }

                if (g.enabled_) {
                    g_results[f]          = results.success_rate;
                    duration_g_results[f] = results.worst_duration;
                } else {
                    std::cout << ";" << results.success_rate;
                }
            }

            if (g.enabled_) {
                g.add_data(g_results);
                duration_g.add_data(duration_g_results);
            } else {
                std::cout << "\n";
            }
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);

        if (!g.enabled_) {
            for (auto& position : scenario.portfolio) {
                if (position.allocation > 0) {
                    std::cout << position.allocation << "% " << position.asset << " ";
                }
            }
        }

        for (size_t f = 1; f <= 24; ++f) {
            scenario.withdraw_frequency = f;

            auto results = swr::simulation(scenario);

            if (!results.message.empty()) {
                std::cout << results.message << "\n";
            }

            if (results.error) {
                return 1;
            }

            std::cout << ";" << results.success_rate;
        }

        std::cout << "\n\n";

        for (float w = 3.0f; w <= 6.0f; w += 0.25f) {
            std::cout << w;

            scenario.wr = w;

            g.add_legend(std::to_string(w));
            std::map<float, float> g_results;

            for (size_t f = 1; f <= 24; ++f) {
                scenario.withdraw_frequency = f;

                auto results = swr::simulation(scenario);

                if (!results.message.empty()) {
                    std::cout << results.message << "\n";
                }

                if (results.error) {
                    return 1;
                }

                if (g.enabled_) {
                    g_results[f] = results.success_rate;
                } else {
                    std::cout << ";" << results.success_rate;
                }
            }

            if (g.enabled_) {
                g.add_data(g_results);
            } else {
                std::cout << "\n";
            }
        }
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    return 0;
}

int frequency_scenario(const std::vector<std::string>& args) {
    if (args.size() < 6) {
        std::cout << "Error: Not enough arguments for the 'frequency' command.\n";
        print_frequency_help();
        return 1;
    }

    const size_t start_year  = atoi(args[1].c_str());
    const size_t end_year    = atoi(args[2].c_str());
    const size_t years       = atoi(args[3].c_str());
    const size_t frequency   = atoi(args[4].c_str());
    const size_t monthly_buy = atoi(args[5].c_str());

    auto portfolio = swr::parse_portfolio("us_stocks:100;", false);
    swr::normalize_portfolio(portfolio);

    auto values = swr::load_values(portfolio);

    const auto months = years * 12;

    std::vector<swr::data>::const_iterator returns;

    float  total       = 0;
    float  max         = 0;
    size_t simulations = 0;

    for (size_t current_year = start_year; current_year <= end_year - years; ++current_year) {
        for (size_t current_month = 1; current_month <= 12; ++current_month) {
            const size_t end_year  = current_year + (current_month - 1 + months - 1) / 12;
            const size_t end_month = 1 + ((current_month - 1) + (months - 1) % 12) % 12;

            size_t months = 0;

            returns = swr::get_start(values[0], current_year, (current_month % 12) + 1);

            float net_worth = 0;

            for (size_t y = current_year; y <= end_year; ++y) {
                for (size_t m = (y == current_year ? current_month : 1); m <= (y == end_year ? end_month : 12); ++m, ++months) {
                    // Adjust the portfolio with the returns
                    net_worth *= returns->value;
                    ++returns;

                    if (months % frequency == frequency - 1) {
                        net_worth += frequency * monthly_buy;
                    }
                }
            }

            total += net_worth;
            ++simulations;

            max = std::max(net_worth, max);
        }
    }

    std::array<float, 6> worst_results{};
    std::array<float, 6> best_results{};
    worst_results.fill(0.0f);
    best_results.fill(0.0f);

    for (size_t current_year = start_year; current_year <= end_year - years; ++current_year) {
        for (size_t current_month = 1; current_month <= 12; ++current_month) {
            const size_t end_year  = current_year + (current_month - 1 + months - 1) / 12;
            const size_t end_month = 1 + ((current_month - 1) + (months - 1) % 12) % 12;

            std::array<float, 6> results{};

            for (size_t freq = 1; freq <= 6; ++freq) {
                size_t months = 0;

                returns = swr::get_start(values[0], current_year, (current_month % 12) + 1);

                float net_worth = 0;

                for (size_t y = current_year; y <= end_year; ++y) {
                    for (size_t m = (y == current_year ? current_month : 1); m <= (y == end_year ? end_month : 12); ++m, ++months) {
                        // Adjust the portfolio with the returns
                        net_worth *= returns->value;
                        ++returns;

                        if (months % freq == freq - 1) {
                            net_worth += freq * monthly_buy;
                        }
                    }
                }

                results[freq - 1] = net_worth;
            }

            for (size_t f = 1; f < 6; ++f) {
                worst_results[f] = std::max(worst_results[f], results[0] - results[f]);
                best_results[f]  = std::min(best_results[f], results[0] - results[f]);
            }
        }
    }

    std::cout << "Average: " << std::fixed << total / simulations << "\n";
    std::cout << "Max: " << std::fixed << max << "\n";
    std::cout << "Simulations: " << simulations << "\n";

    for (size_t f = 1; f < 6; ++f) {
        std::cout << "Worst case " << f + 1 << " : " << worst_results[f] << "\n";
    }

    for (size_t f = 1; f < 6; ++f) {
        std::cout << "Best case " << f + 1 << " : " << best_results[f] << "\n";
    }

    return 0;
}

int analysis_scenario(const std::vector<std::string>& args) {
    if (args.size() < 2) {
        std::cout << "Not enough arguments for analysis\n";
        return 1;
    }

    size_t start_year = atoi(args[1].c_str());
    size_t end_year   = atoi(args[2].c_str());

    auto portfolio = swr::parse_portfolio("ch_stocks:10;us_stocks:50;us_bonds:50;gold:10;", false);

    auto values            = swr::load_values(portfolio);
    auto ch_inflation_data = swr::load_inflation(values, "ch_inflation");
    auto us_inflation_data = swr::load_inflation(values, "us_inflation");

    swr::Graph yearly_inflation_graph(true, "Yearly Inflation");
    swr::Graph yearly_stocks_graph(true, "Yearly Stock Returns");
    swr::Graph gold_graph(true, "Historical Gold Price");

    yearly_inflation_graph.xtitle_ = "Years";
    yearly_stocks_graph.xtitle_    = "Years";
    gold_graph.xtitle_             = "Years";

    auto to_returns_graph = [start_year, end_year](auto& graph, const auto& data, std::string_view title) {
        std::map<float, float> yearly_results;
        for (auto& value : data) {
            if (value.year < start_year || value.year > end_year) {
                continue;
            }
            if (value.month == 1) {
                yearly_results[value.year] = 1.0f;
            }
            yearly_results[value.year] *= value.value;
            if (value.month == 12) {
                yearly_results[value.year] = 100.0f * (yearly_results[value.year] - 1.0f);
            }
        }
        graph.add_legend(title);
        graph.add_data(yearly_results);
    };

    auto to_price_graph = [start_year, end_year](auto& graph, const auto& data, std::string_view title) {
        std::map<float, float> yearly_results;
        for (auto& value : data) {
            if (value.year < start_year || value.year > end_year) {
                continue;
            }

            if (yearly_results.empty()) {
                yearly_results[value.year] = 100.0f;
            } else if (value.month == 1) {
                yearly_results[value.year] = yearly_results[value.year - 1];
            }
            yearly_results[value.year] *= value.value;
        }
        graph.add_legend(title);
        graph.add_data(yearly_results);
    };

    to_returns_graph(yearly_inflation_graph, ch_inflation_data, "Inflation CH");
    to_returns_graph(yearly_inflation_graph, us_inflation_data, "Inflation US");

    to_returns_graph(yearly_stocks_graph, values[0], "CH Stocks");
    to_returns_graph(yearly_stocks_graph, values[1], "US Stocks");
    to_price_graph(gold_graph, values[3], "Gold");

    auto analyzer = [&](auto& v, const std::string& name) {
        float monthly_average = 0.0f;

        float       worst_month = 1.0f;
        std::string worst_month_str;

        float       best_month = 0.0f;
        std::string best_month_str;

        size_t negative = 0;
        size_t total    = 0;

        auto yearly_returns = to_yearly_returns(v);

        for (auto value : v) {
            if (value.year >= start_year && value.year <= end_year) {
                if (value.value < worst_month) {
                    worst_month     = value.value;
                    worst_month_str = std::to_string(value.year) + "." + std::to_string(value.month);
                }

                if (value.value > best_month) {
                    best_month     = value.value;
                    best_month_str = std::to_string(value.year) + "." + std::to_string(value.month);
                }

                ++total;

                if (value.value < 1.0f) {
                    ++negative;
                }

                monthly_average += value.value;
            }
        }

        std::cout << name << " p40 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 40) - 1.0f) << "%\n";
        std::cout << name << " p50 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 50) - 1.0f) << "%\n";
        std::cout << name << " p60 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 60) - 1.0f) << "%\n";

        std::cout << name << " average monthly returns: +" << 100.0f * ((monthly_average / total) - 1.0f) << "%\n";
        std::cout << name << " best monthly returns: +" << 100.0f * (best_month - 1.0f) << "% (" << best_month_str << ")\n";
        std::cout << name << " worst monthly returns: -" << 100.0f * (1.0f - worst_month) << "% (" << worst_month_str << ")\n";
        std::cout << name << " Negative months: " << negative << " (" << 100.0f * (negative / static_cast<float>(total)) << "%)\n";
    };

    analyzer(values[0], "CH Stocks");
    analyzer(values[1], "US Stocks");
    analyzer(values[2], "US Bonds");
    analyzer(us_inflation_data, "US Inflation");
    analyzer(ch_inflation_data, "CH Inflation");

    yearly_inflation_graph.flush();
    std::cout << "\n";
    yearly_stocks_graph.flush();
    std::cout << "\n";
    gold_graph.flush();
    std::cout << "\n";

    return 0;
}

int portfolio_analysis_scenario(const std::vector<std::string>& args) {
    if (args.size() < 2) {
        std::cout << "Not enough arguments for portfolio_analysis\n";
        return 1;
    }

    auto portfolio = swr::parse_portfolio(args[1], false);

    auto values = swr::load_values(portfolio);

    std::cout << "Number of assets: " << values.size() << "\n";

    swr::data_vector merged = values[0];

    for (size_t n = 0; n < merged.size(); ++n) {
        merged[n].value *= portfolio[0].allocation / 100.0f;

        for (size_t i = 1; i < values.size(); ++i) {
            merged[n].value += (portfolio[i].allocation / 100.0f) * values[i][n].value;
        }
    }

    auto yearly_returns = to_yearly_returns(merged);

    std::cout << " p40 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 40) - 1.0f) << "%\n";
    std::cout << " p50 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 50) - 1.0f) << "%\n";
    std::cout << " p60 yearly returns: " << 100.0f * (swr::percentile(yearly_returns, 60) - 1.0f) << "%\n";

    auto cagr_returns = to_cagr_returns(portfolio, 20);

    auto adjusted_factor = 0.0f;

    for (auto& asset : portfolio) {
        if (asset.asset == "us_bonds") {
            adjusted_factor = 3.0f * asset.allocation / 100.0f;
        }
    }

    std::cout << " p30 20-year cagr returns: " << 100.0f * swr::percentile(cagr_returns, 30) - adjusted_factor << "%\n";
    std::cout << " p40 20-year cagr returns: " << 100.0f * swr::percentile(cagr_returns, 40) - adjusted_factor << "%\n";
    std::cout << " p50 20-year cagr returns: " << 100.0f * swr::percentile(cagr_returns, 50) - adjusted_factor << "%\n";
    std::cout << " p60 20-year cagr returns: " << 100.0f * swr::percentile(cagr_returns, 60) - adjusted_factor << "%\n";
    std::cout << " p70 20-year cagr returns: " << 100.0f * swr::percentile(cagr_returns, 70) - adjusted_factor << "%\n";

    return 0;
}

int cape_graph_scenario(const std::vector<std::string>& args) {
    if (args.size() < 4) {
        std::cout << "Error: Not enough arguments for the 'cape_graph' command.\n";
        return 1;
    }

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio("us_stocks:100;", true);
    const auto& inflation = "us_inflation";

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::StringGraph initial_final_graph(true, "Withdrawal (%)", "bar-graph");
    initial_final_graph.title_  = "Initial and final withdrawals of CAPE-based strategies";
    initial_final_graph.xtitle_ = "Method";
    initial_final_graph.set_extra(R"("legend_position": "left",)");

    initial_final_graph.add_legend("Initial");
    initial_final_graph.add_legend("Final");

    std::map<std::string, float> initial_data;
    std::map<std::string, float> final_data;

    swr::StringGraph average_median_graph(true, "Withdrawal (%)", "bar-graph");
    average_median_graph.title_  = "Average and median withdrawals of CAPE-based strategies";
    average_median_graph.xtitle_ = "Method";
    average_median_graph.set_extra(R"("legend_position": "left",)");

    average_median_graph.add_legend("Average");
    average_median_graph.add_legend("Median");

    std::map<std::string, float> average_data;
    std::map<std::string, float> median_data;

    swr::StringGraph min_max_graph(true, "Withdrawal (%)", "bar-graph");
    min_max_graph.title_  = "Min and max withdrawals of CAPE-based strategies";
    min_max_graph.xtitle_ = "Method";
    min_max_graph.set_extra(R"("legend_position": "left",)");

    min_max_graph.add_legend("Min");
    min_max_graph.add_legend("Max");

    std::map<std::string, float> min_data;
    std::map<std::string, float> max_data;

    swr::StringGraph tv_graph(true, "Value (USD)", "bar-graph");
    tv_graph.title_  = "Terminal values of CAPE-based strategies";
    tv_graph.xtitle_ = "Method";
    tv_graph.set_extra(R"("legend_position": "left",)");

    tv_graph.add_legend("Min");
    tv_graph.add_legend("Median");
    tv_graph.add_legend("Avg");
    tv_graph.add_legend("Max");

    std::map<std::string, float> min_tv_data;
    std::map<std::string, float> median_tv_data;
    std::map<std::string, float> avg_tv_data;
    std::map<std::string, float> max_tv_data;

    swr::StringGraph worst_graph(true, "Value (USD)", "bar-graph");
    worst_graph.title_  = "Worst drops in spending of CAPE-based strategies";
    worst_graph.xtitle_ = "Method";
    worst_graph.set_extra(R"("legend_position": "left",)");

    worst_graph.add_legend("1Y Drops");
    worst_graph.add_legend("5Y Drops");
    worst_graph.add_legend("10Y Drops");
    worst_graph.add_legend("15Y Drops");

    std::map<std::string, float> worst_1y_data;
    std::map<std::string, float> worst_5y_data;
    std::map<std::string, float> worst_10y_data;
    std::map<std::string, float> worst_15y_data;

    swr::StringGraph longest_graph(true, "Time (Years)", "bar-graph");
    longest_graph.title_  = "Longest drops in spending of CAPE-based strategies";
    longest_graph.xtitle_ = "Method";
    longest_graph.set_extra(R"("legend_position": "none",)");

    longest_graph.add_legend("Longest Drops");

    std::map<std::string, float> longest_drops_data;

    swr::StringGraph swr_graph(true, "SWR (%)", "bar-graph");
    swr_graph.title_  = "SWR of CAPE-based strategies";
    swr_graph.xtitle_ = "Method";
    swr_graph.set_extra(R"("legend_position": "left",)");

    swr_graph.add_legend("Min");

    std::map<std::string, float> swr_data;

    auto initial_final = [&](const std::string & name, const swr::results & results) {
        auto initial_spending = 0.0f;
        auto final_spending = 0.0f;

        for (const auto & spending_history : results.spending_rel.values) {
            initial_spending += spending_history.front();
            final_spending += spending_history.back();
        }

        // Get the average
        initial_spending /= results.spending_rel.values.size();
        final_spending /= results.spending_rel.values.size();

        initial_data[name] = 100.0f * initial_spending;
        final_data[name] = 100.0f * final_spending;
    };

    auto min_max = [&](const std::string & name, const swr::results & results) {
        auto min_spending = results.spending_rel.values.front().front();
        auto max_spending = results.spending_rel.values.front().front();

        for (const auto & spending_history : results.spending_rel.values) {
            for (auto spending : spending_history) {
                min_spending = std::min(min_spending, spending);
                max_spending = std::max(max_spending, spending);
            }
        }

        min_data[name] = 100.0f * min_spending;
        max_data[name] = 100.0f * max_spending;
    };

    auto avg_median = [&](const std::string & name, const swr::results & results) {
        std::vector<float> values;

        for (const auto & spending_history : results.spending_rel.values) {
            for (auto spending : spending_history) {
                values.push_back(spending);
            }
        }

        std::ranges::sort(values);

        average_data[name] = 100.0f * std::ranges::fold_left(values, 0.0f, std::plus<float>()) / values.size();
        median_data[name] = 100.0f * values[values.size() / 2];
    };

    auto tv = [&](const std::string & name, const swr::results & results) {
        min_tv_data[name] = results.tv.worst;
        median_tv_data[name] = results.tv.median;
        avg_tv_data[name] = results.tv.average;
        max_tv_data[name] = results.tv.best;
    };
    
    auto drops = [&](const std::string & name, const swr::results & results) {
        float worst_1y = 0.0f;
        float worst_5y = 0.0f;
        float worst_10y = 0.0f;
        float worst_15y = 0.0f;

        for (const auto & spending_history : results.spending_nominal.values) {
            for (size_t i = 1; i < spending_history.size(); ++i) {
                if (spending_history[i-1] > spending_history[i]) {
                    float drop =  1.0f - spending_history[i] / spending_history[i - 1];
                    worst_1y = std::max(worst_1y, drop * 100.0f);
                }
            }

            for (size_t i = 5; i < spending_history.size(); ++i) {
                if (spending_history[i-5] > spending_history[i]) {
                    float drop =  1.0f - spending_history[i] / spending_history[i - 5];
                    worst_5y = std::max(worst_5y, drop * 100.0f);
                }
            }

            for (size_t i = 10; i < spending_history.size(); ++i) {
                if (spending_history[i-10] > spending_history[i]) {
                    float drop =  1.0f - spending_history[i] / spending_history[i - 10];
                    worst_10y = std::max(worst_10y, drop * 100.0f);
                }
            }

            for (size_t i = 15; i < spending_history.size(); ++i) {
                if (spending_history[i-15] > spending_history[i]) {
                    float drop =  1.0f - spending_history[i] / spending_history[i - 15];
                    worst_15y = std::max(worst_15y, drop * 100.0f);
                }
            }
        }

        worst_1y_data[name] = worst_1y;
        worst_5y_data[name] = worst_5y;
        worst_10y_data[name] = worst_10y;
        worst_15y_data[name] = worst_15y;
    };
    
    auto longest = [&](const std::string & name, const swr::results & results) {
        size_t longest_drop = 0;

        for (const auto & spending_history : results.spending_nominal.values) {
            auto base = 0;

            for (size_t i = 1; i < spending_history.size(); ++i) {
                if (spending_history[i] < spending_history[base]) {
                    longest_drop = std::max(longest_drop, i - base);
                } else {
                    // Restart at i
                    base = i;
                }
            }
        }

        longest_drops_data[name] = float(longest_drop);
    };

    scenario.minimum = 0.0f;

    auto start = std::chrono::high_resolution_clock::now();

    {
        auto current_scenario = scenario;

        current_scenario.cape_alpha = 4.0f;
        current_scenario.cape_beta = 0.0f;
        current_scenario.wmethod = swr::WithdrawalMethod::CAPE;

        const auto results = swr::simulation(current_scenario);

        initial_final("Fixed 4%", results);
        min_max("Fixed 4%", results);
        avg_median("Fixed 4%", results);
        tv("Fixed 4%", results);
        drops("Fixed 4%", results);
        longest("Fixed 4%", results);
        swr_data["Fixed 4%"] = 4.0;
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 1.0f;
        cape_scenario.cape_beta = 0.5f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=1.0/b=0.5", results);
        min_max("a=1.0/b=0.5", results);
        avg_median("a=1.0/b=0.5", results);
        tv("a=1.0/b=0.5", results);
        drops("a=1.0/b=0.5", results);
        longest("a=1.0/b=0.5", results);
        swr_data["a=1.0/b=0.5"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 1.5f;
        cape_scenario.cape_beta = 0.5f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=1.5/b=0.5", results);
        min_max("a=1.5/b=0.5", results);
        avg_median("a=1.5/b=0.5", results);
        tv("a=1.5/b=0.5", results);
        drops("a=1.5/b=0.5", results);
        longest("a=1.5/b=0.5", results);
        swr_data["a=1.5/b=0.5"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 2.08f;
        cape_scenario.cape_beta = 0.4f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=2.08/b=0.4", results);
        min_max("a=2.08/b=0.4", results);
        avg_median("a=2.08/b=0.4", results);
        tv("a=2.08/b=0.4", results);
        drops("a=2.08/b=0.4", results);
        longest("a=2.08/b=0.4", results);
        swr_data["a=2.08/b=0.4"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 1.42f;
        cape_scenario.cape_beta = 0.6f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=1.42/b=0.6", results);
        min_max("a=1.42/b=0.6", results);
        avg_median("a=1.42/b=0.6", results);
        tv("a=1.42/b=0.6", results);
        drops("a=1.42/b=0.6", results);
        longest("a=1.42/b=0.6", results);
        swr_data["a=1.42/b=0.6"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 2.0f;
        cape_scenario.cape_beta = 0.5f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=2.0/b=0.5", results);
        min_max("a=2.0/b=0.5", results);
        avg_median("a=2.0/b=0.5", results);
        tv("a=2.0/b=0.5", results);
        drops("a=2.0/b=0.5", results);
        longest("a=2.0/b=0.5", results);
        swr_data["a=2.0/b=0.5"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 3.0f;
        cape_scenario.cape_beta = 0.3f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=3.0/b=0.3", results);
        min_max("a=3.0/b=0.3", results);
        avg_median("a=3.0/b=0.3", results);
        tv("a=3.0/b=0.3", results);
        drops("a=3.0/b=0.3", results);
        longest("a=3.0/b=0.3", results);
        swr_data["a=3.0/b=0.3"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    {
        auto cape_scenario = scenario;

        cape_scenario.wmethod = swr::WithdrawalMethod::CAPE;
        cape_scenario.cape_alpha = 0.0f;
        cape_scenario.cape_beta = 1.0f;

        const auto results = swr::simulation(cape_scenario);

        initial_final("a=0.0/b=1.0", results);
        min_max("a=0.0/b=1.0", results);
        avg_median("a=0.0/b=1.0", results);
        tv("a=0.0/b=1.0", results);
        drops("a=0.0/b=1.0", results);
        longest("a=0.0/b=1.0", results);
        swr_data["a=0.0/b=1.0"] = cape_scenario.cape_alpha + 100.0f * cape_scenario.cape_beta * (1.0f / 40.0f);
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    initial_final_graph.add_data(initial_data);
    initial_final_graph.add_data(final_data);

    min_max_graph.add_data(min_data);
    min_max_graph.add_data(max_data);

    average_median_graph.add_data(average_data);
    average_median_graph.add_data(median_data);

    tv_graph.add_data(min_tv_data);
    tv_graph.add_data(median_tv_data);
    tv_graph.add_data(avg_tv_data);
    tv_graph.add_data(max_tv_data);

    worst_graph.add_data(worst_1y_data);
    worst_graph.add_data(worst_5y_data);
    worst_graph.add_data(worst_10y_data);
    worst_graph.add_data(worst_15y_data);

    longest_graph.add_data(longest_drops_data);

    swr_graph.add_data(swr_data);

    return 0;
}

int allocation_scenario() {
    swr::Graph g_us(true, "Annualized Yearly Returns (%)", "bar-graph");
    g_us.title_  = "US Portfolio Allocation Annualized Returns";
    g_us.xtitle_ = "Portfolio";

    swr::Graph g_ch(true, "Annualized Yearly Returns (%)", "bar-graph");
    g_ch.title_  = "CH Portfolio Allocation Annualized Returns";
    g_ch.xtitle_ = "Portfolio";

    swr::Graph gv_us(true, "Volatility", "bar-graph");
    gv_us.title_  = "US Portfolio Volatility";
    gv_us.xtitle_ = "Portfolio";

    swr::Graph gv_ch(true, "Volatility", "bar-graph");
    gv_ch.title_  = "CH Portfolio Volatility";
    gv_ch.xtitle_ = "Portfolio";

    constexpr bool geometric = true;

    auto analyzer = [](swr::Graph& g, std::string_view name, std::string_view portfolio_view) {
        auto portfolio = swr::parse_portfolio(portfolio_view, false);
        auto values    = swr::load_values(portfolio);

        float  ar_average  = 0.0f;
        float  geo_average = 1.0f;
        float  temp        = 1.0f;
        size_t c           = 0;

        for (size_t i = 0; i < values[0].size(); ++i) {
            if (values[0][i].month == 1) {
                temp = 1.0f;
            }

            float compound = 0.0f;
            for (size_t p = 0; p < portfolio.size(); ++p) {
                compound += (portfolio[p].allocation / 100.0f) * values[p][i].value;
            }
            temp *= compound;

            if (values[0][i].month == 12) {
                ar_average += temp - 1.0f;
                geo_average *= temp;
                ++c;
            }
        }

        std::map<float, float> average_returns;
        if (geometric) {
            average_returns[1.0f] = 100.0f * (std::pow(geo_average, 1.0f / c) - 1.0f);
        } else {
            average_returns[1.0f] = 100.0f * (ar_average / c);
        }

        g.add_legend(name);
        g.add_data(average_returns);
    };

    auto v_analyzer = [](swr::Graph& g, std::string_view name, std::string_view portfolio_view) {
        auto portfolio = swr::parse_portfolio(portfolio_view, false);
        auto values    = swr::load_values(portfolio);

        float mean = 0.0f;
        float diff = 0.0f;

        for (size_t i = 0; i < values[0].size(); ++i) {
            float compound = 0.0f;
            for (size_t p = 0; p < portfolio.size(); ++p) {
                compound += (portfolio[p].allocation / 100.0f) * values[p][i].value;
            }
            mean += compound - 1.0f;
        }

        mean = mean / values[0].size();

        for (size_t i = 0; i < values[0].size(); ++i) {
            float compound = 0.0f;
            for (size_t p = 0; p < portfolio.size(); ++p) {
                compound += (portfolio[p].allocation / 100.0f) * values[p][i].value;
            }
            diff += (compound - 1.0f - mean) * (compound - 1.0f - mean);
        }

        std::map<float, float> volatility;
        volatility[1.0f] = std::sqrt(100.0f * diff / values[0].size());

        g.add_legend(name);
        g.add_data(volatility);
    };

    analyzer(g_us, "100/0", "us_stocks:100;us_bonds:0;");
    analyzer(g_us, "90/10", "us_stocks:90;us_bonds:10;");
    analyzer(g_us, "80/20", "us_stocks:80;us_bonds:20;");
    analyzer(g_us, "70/30", "us_stocks:70;us_bonds:30;");
    analyzer(g_us, "60/40", "us_stocks:60;us_bonds:40;");
    analyzer(g_us, "50/50", "us_stocks:50;us_bonds:50;");
    analyzer(g_us, "40/60", "us_stocks:40;us_bonds:60;");
    analyzer(g_us, "30/70", "us_stocks:30;us_bonds:70;");
    analyzer(g_us, "20/80", "us_stocks:20;us_bonds:80;");
    analyzer(g_us, "10/90", "us_stocks:10;us_bonds:90;");
    analyzer(g_us, "0/100", "us_stocks:0;us_bonds:100;");

    analyzer(g_ch, "100/0", "ch_stocks:100;ch_bonds:0;");
    analyzer(g_ch, "90/10", "ch_stocks:90;ch_bonds:10;");
    analyzer(g_ch, "80/20", "ch_stocks:80;ch_bonds:20;");
    analyzer(g_ch, "70/30", "ch_stocks:70;ch_bonds:30;");
    analyzer(g_ch, "60/40", "ch_stocks:60;ch_bonds:40;");
    analyzer(g_ch, "50/50", "ch_stocks:50;ch_bonds:50;");
    analyzer(g_ch, "40/60", "ch_stocks:40;ch_bonds:60;");
    analyzer(g_ch, "30/70", "ch_stocks:30;ch_bonds:70;");
    analyzer(g_ch, "20/80", "ch_stocks:20;ch_bonds:80;");
    analyzer(g_ch, "10/90", "ch_stocks:10;ch_bonds:90;");
    analyzer(g_ch, "0/100", "ch_stocks:0;ch_bonds:100;");

    v_analyzer(gv_us, "100/0", "us_stocks:100;us_bonds:0;");
    v_analyzer(gv_us, "90/10", "us_stocks:90;us_bonds:10;");
    v_analyzer(gv_us, "80/20", "us_stocks:80;us_bonds:20;");
    v_analyzer(gv_us, "70/30", "us_stocks:70;us_bonds:30;");
    v_analyzer(gv_us, "60/40", "us_stocks:60;us_bonds:40;");
    v_analyzer(gv_us, "50/50", "us_stocks:50;us_bonds:50;");
    v_analyzer(gv_us, "40/60", "us_stocks:40;us_bonds:60;");
    v_analyzer(gv_us, "30/70", "us_stocks:30;us_bonds:70;");
    v_analyzer(gv_us, "20/80", "us_stocks:20;us_bonds:80;");
    v_analyzer(gv_us, "10/90", "us_stocks:10;us_bonds:90;");
    v_analyzer(gv_us, "0/100", "us_stocks:0;us_bonds:100;");

    v_analyzer(gv_ch, "100/0", "ch_stocks:100;ch_bonds:0;");
    v_analyzer(gv_ch, "90/10", "ch_stocks:90;ch_bonds:10;");
    v_analyzer(gv_ch, "80/20", "ch_stocks:80;ch_bonds:20;");
    v_analyzer(gv_ch, "70/30", "ch_stocks:70;ch_bonds:30;");
    v_analyzer(gv_ch, "60/40", "ch_stocks:60;ch_bonds:40;");
    v_analyzer(gv_ch, "50/50", "ch_stocks:50;ch_bonds:50;");
    v_analyzer(gv_ch, "40/60", "ch_stocks:40;ch_bonds:60;");
    v_analyzer(gv_ch, "30/70", "ch_stocks:30;ch_bonds:70;");
    v_analyzer(gv_ch, "20/80", "ch_stocks:20;ch_bonds:80;");
    v_analyzer(gv_ch, "10/90", "ch_stocks:10;ch_bonds:90;");
    v_analyzer(gv_ch, "0/100", "ch_stocks:0;ch_bonds:100;");

    g_us.flush();
    std::cout << "\n";

    g_ch.flush();
    std::cout << "\n";

    gv_us.flush();
    std::cout << "\n";

    gv_ch.flush();
    std::cout << "\n";

    return 0;
}

int term_scenario(const std::vector<std::string>& args) {
    if (args.size() < 2) {
        std::cout << "Not enough arguments for term\n";
        return 1;
    }

    const size_t min = atoi(args[1].c_str());
    const size_t max = atoi(args[2].c_str());

    swr::Graph average_graph(true, "Average Returns (%)");
    swr::Graph worst_graph(true, "Worst Returns (%)");
    swr::Graph worst5_graph(true, "98th Percentile Worst Returns (%)");
    swr::Graph best_graph(true, "Best Returns (%)");
    swr::Graph chance_graph(true, "Likelihood of positive returns (%)");

    average_graph.xtitle_ = "Months";
    worst_graph.xtitle_   = "Months";
    worst5_graph.xtitle_  = "Months";
    best_graph.xtitle_    = "Months";
    chance_graph.xtitle_  = "Months";

    auto compute_multiple = [&](std::string_view asset) {
        average_graph.add_legend(swr::asset_to_string(asset));
        best_graph.add_legend(swr::asset_to_string(asset));
        worst_graph.add_legend(swr::asset_to_string(asset));
        worst5_graph.add_legend(swr::asset_to_string(asset));
        chance_graph.add_legend(swr::asset_to_string(asset));

        std::map<float, float> average_results;
        std::map<float, float> best_results;
        std::map<float, float> worst_results;
        std::map<float, float> worst5_results;
        std::map<float, float> chance_results;

        auto compute = [&](size_t term, std::string_view asset) {
            auto portfolio = swr::parse_portfolio(std::string(asset) + ":100;", false);
            auto values    = swr::load_values(portfolio);

            auto start = values[0].begin();
            auto end   = values[0].end();

            float total = 0.0f;

            std::vector<float> results;
            results.reserve(1024);

            while (true) {
                auto it = start;

                float total_returns = 1.0f;

                for (size_t i = 0; i < term; ++i) {
                    total_returns *= it->value;
                    ++it;

                    if (it == end) {
                        break;
                    }
                }

                if (it == end) {
                    break;
                }

                results.push_back(total_returns);
                total += total_returns;

                ++start;
            }

            std::ranges::sort(results);

            size_t negative_returns = 0;
            for (size_t i = 0; i < results.size(); ++i) {
                if (results[i] >= 1.0f) {
                    negative_returns = i;
                    break;
                }
            }

            best_results[term]    = 100.0f * (results.back() - 1.0f);
            worst_results[term]   = 100.0f * (results.front() - 1.0f);
            worst5_results[term]  = 100.0f * (results[0.02f * results.size()] - 1.0f);
            average_results[term] = 100.0f * (total / results.size() - 1.0f);
            chance_results[term]  = 100.0f * (1.0f - static_cast<float>(negative_returns) / results.size());
        };

        for (size_t i = min; i <= max; ++i) {
            compute(i, asset);
        }

        average_graph.add_data(average_results);
        best_graph.add_data(best_results);
        worst_graph.add_data(worst_results);
        worst5_graph.add_data(worst5_results);
        chance_graph.add_data(chance_results);
    };

    compute_multiple("us_stocks");
    compute_multiple("us_bonds");
    compute_multiple("ex_us_stocks");
    compute_multiple("ch_stocks");
    compute_multiple("ch_bonds");
    compute_multiple("gold");

    average_graph.flush();
    std::cout << "\n";
    worst_graph.flush();
    std::cout << "\n";
    worst5_graph.flush();
    std::cout << "\n";
    chance_graph.flush();
    std::cout << "\n";
    best_graph.flush();
    std::cout << "\n";

    return 0;
}

int glidepath_scenario(std::string_view command, const std::vector<std::string>& args) {
    std::cout << "\n";
    swr::scenario scenario;

    const bool graph = command == "glidepath_graph" || command == "reverse_glidepath_graph";

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    float start_wr = 3.0f;
    if (args.size() > 7) {
        start_wr = atof(args[7].c_str());
    }

    float end_wr = 6.0f;
    if (args.size() > 8) {
        end_wr = atof(args[8].c_str());
    }

    float add_wr = 0.1f;
    if (args.size() > 9) {
        add_wr = atof(args[9].c_str());
    }

    swr::normalize_portfolio(scenario.portfolio);
    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    std::stringstream failsafe_ss;

    auto success_only = [&](swr::Graph& g, auto title) {
        if (g.enabled_) {
            swr::multiple_wr_success_graph(g, title, false, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets(title, scenario, start_wr, end_wr, add_wr);
        }
    };

    auto failsafe_and_success = [&](swr::Graph& g, auto title) {
        success_only(g, title);
        swr::failsafe_swr(title, scenario, 6.0f, 0.0f, 0.01f, failsafe_ss);
    };

    if (command == "glidepath" || command == "glidepath_graph") {
        swr::Graph g_80_100(graph);
        g_80_100.title_ = std::format("Equity Glidepaths - 80 - 100\% stocks - {} Years", scenario.years);

        swr::Graph g_60_100(graph);
        g_60_100.title_ = std::format("Equity Glidepaths - 60 - 100\% stocks - {} Years", scenario.years);

        swr::Graph g_60_80(graph);
        g_60_80.title_ = std::format("Equity Glidepaths - 60 - 80\% stocks - {} Years", scenario.years);

        swr::Graph g_40_80(graph);
        g_40_80.title_ = std::format("Equity Glidepaths - 40 - 80\% stocks - {} Years", scenario.years);

        swr::Graph g_40_100(graph);
        g_40_100.title_ = std::format("Equity Glidepaths - 40 - 100\% stocks - {} Years", scenario.years);

        scenario.glidepath               = false;
        scenario.portfolio[0].allocation = 40;
        scenario.portfolio[1].allocation = 60;
        failsafe_and_success(g_40_80, "Static 40%");
        success_only(g_40_100, "Static 40%");

        scenario.glidepath = true;
        scenario.gp_goal   = 80.0f;

        scenario.gp_pass = 0.2;
        failsafe_and_success(g_40_80, "40%-80% +0.2");

        scenario.gp_pass = 0.3;
        failsafe_and_success(g_40_80, "40%-80% +0.3");

        scenario.gp_pass = 0.4;
        failsafe_and_success(g_40_80, "40%-80% +0.4");

        scenario.gp_pass = 0.5;
        failsafe_and_success(g_40_80, "40%-80% +0.5");

        scenario.glidepath = true;
        scenario.gp_goal   = 100.0f;

        scenario.gp_pass = 0.2;
        failsafe_and_success(g_40_100, "40%-100% 0.2");

        scenario.gp_pass = 0.3;
        failsafe_and_success(g_40_100, "40%-100% +0.3");

        scenario.gp_pass = 0.4;
        failsafe_and_success(g_40_100, "40%-100% +0.4");

        scenario.gp_pass = 0.5;
        failsafe_and_success(g_40_100, "40%-100% +0.5");

        scenario.glidepath               = false;
        scenario.portfolio[0].allocation = 60;
        scenario.portfolio[1].allocation = 40;
        failsafe_and_success(g_60_100, "Static 60%");
        success_only(g_60_80, "Static 60%");
        success_only(g_40_100, "Static 60%");
        success_only(g_40_80, "Static 60%");

        scenario.glidepath = true;
        scenario.gp_goal   = 80.0f;

        scenario.gp_pass = 0.2;
        failsafe_and_success(g_60_80, "60%-80% +0.2");

        scenario.gp_pass = 0.3;
        failsafe_and_success(g_60_80, "60%-80% +0.3");

        scenario.gp_pass = 0.4;
        failsafe_and_success(g_60_80, "60%-80% +0.4");

        scenario.gp_pass = 0.5;
        failsafe_and_success(g_60_80, "60%-80% +0.5");

        scenario.glidepath = true;
        scenario.gp_goal   = 100.0f;

        scenario.gp_pass = 0.2;
        failsafe_and_success(g_60_100, "60%-100% +0.2");

        scenario.gp_pass = 0.3;
        failsafe_and_success(g_60_100, "60%-100% +0.3");

        scenario.gp_pass = 0.4;
        failsafe_and_success(g_60_100, "60%-100% +0.4");

        scenario.gp_pass = 0.5;
        failsafe_and_success(g_60_100, "60%-100% +0.5");

        scenario.glidepath               = false;
        scenario.portfolio[0].allocation = 80;
        scenario.portfolio[1].allocation = 20;
        failsafe_and_success(g_80_100, "Static 80%");
        success_only(g_60_100, "Static 80%");
        success_only(g_60_80, "Static 80%");
        success_only(g_40_80, "Static 80%");
        success_only(g_40_100, "Static 80%");

        scenario.glidepath = true;
        scenario.gp_goal   = 100.0f;

        scenario.gp_pass = 0.2;
        failsafe_and_success(g_80_100, "80%-100% +0.2");

        scenario.gp_pass = 0.3;
        failsafe_and_success(g_80_100, "80%-100% +0.3");

        scenario.gp_pass = 0.4;
        failsafe_and_success(g_80_100, "80%-100% +0.4");

        scenario.gp_pass = 0.5;
        failsafe_and_success(g_80_100, "80%-100% +0.5");

        scenario.glidepath               = false;
        scenario.portfolio[0].allocation = 100;
        scenario.portfolio[1].allocation = 0;
        failsafe_and_success(g_80_100, "Static 100%");
        success_only(g_60_100, "Static 100%");
        success_only(g_40_100, "Static 100%");
    } else {
        swr::Graph r_g(graph);
        r_g.title_ = std::format("Reverse Equity Glidepaths - 100 - 80\% stocks - {} Years", scenario.years);

        scenario.glidepath               = false;
        scenario.portfolio[0].allocation = 80;
        scenario.portfolio[1].allocation = 20;
        failsafe_and_success(r_g, "Static 80%");

        scenario.portfolio[0].allocation = 100;
        scenario.portfolio[1].allocation = 0;
        failsafe_and_success(r_g, "Static 100%");

        scenario.glidepath = true;
        scenario.gp_goal   = 80.0f;

        scenario.gp_pass = -0.2;
        failsafe_and_success(r_g, "100%-80% -0.2");

        scenario.gp_pass = -0.3;
        failsafe_and_success(r_g, "100%-80% -0.3");

        scenario.gp_pass = -0.4;
        failsafe_and_success(r_g, "100%-80% -0.4");

        scenario.gp_pass = -0.5;
        failsafe_and_success(r_g, "100%-80% -0.5");
    }

    std::cout << "\n";
    std::cout << "Portfolio;Failsafe;1%;5%;10%;25%\n";
    std::cout << failsafe_ss.str();

    return 0;
}

int failsafe_scenario(std::string_view command, const std::vector<std::string>& args) {
    const bool graph = command == "failsafe_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    float portfolio_add = 10;
    if (args.size() > 7) {
        portfolio_add = atof(args[7].c_str());
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph, "Failsafe SWR (%)");
    g.title_  = std::format("Failsafe Withdrawal Rates - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    g.xtitle_ = "Stocks Allocation (%)";

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        std::cout << "Portfolio;Failsafe;1%;5%;10%;25%\n";

        if (g.enabled_) {
            std::map<float, float> results;

            for (size_t i = 0; i <= 100; i += portfolio_add) {
                scenario.portfolio[0].allocation = static_cast<float>(i);
                scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                swr::failsafe_swr("", scenario, 6.0f, 0.0f, 0.01f, std::cout);
                results[i] = swr::failsafe_swr_one(scenario, 6.0f, 0.0f, 0.01f, 0.0f);
            }

            g.add_legend("Failsafe SWR");
            g.add_data(results);
        } else {
            for (size_t i = 0; i <= 100; i += portfolio_add) {
                scenario.portfolio[0].allocation = static_cast<float>(i);
                scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                swr::failsafe_swr("", scenario, 6.0f, 0.0f, 0.01f, std::cout);
            }
        }
    } else {
        std::cout << "Portfolio;Failsafe;1%;5%;10%;25%\n";
        swr::normalize_portfolio(scenario.portfolio);
        swr::failsafe_swr("", scenario, 6.0f, 0.0f, 0.01f, std::cout);
    }

    return 0;
}

int data_graph_scenario(const std::vector<std::string>& args) {
    if (args.size() < 4) {
        std::cout << "Not enough arguments for data_graph\n";
        return 1;
    }

    const size_t start_year = atoi(args[1].c_str());
    const size_t end_year   = atoi(args[2].c_str());
    auto         portfolio  = swr::parse_portfolio(args[3], false);
    auto         values     = swr::load_values(portfolio);

    swr::Graph graph(true);

    for (size_t i = 0; i < portfolio.size(); ++i) {
        graph.add_legend(swr::asset_to_string_percent(portfolio[i].asset));

        std::map<float, float> results;
        float                  acc_value = 1;

        for (auto& value : values[i]) {
            if (value.year >= start_year) {
                if (value.month == 12) {
                    results[value.year] = acc_value;
                }
                acc_value *= value.value;
            }
            if (value.year > end_year) {
                break;
            }
        }

        graph.add_data(results);
    }

    return 0;
}

int data_time_graph_scenario(const std::vector<std::string>& args) {
    if (args.size() < 5) {
        std::cout << "Not enough arguments for data_time_graph\n";
        return 1;
    }

    const size_t start_year = atoi(args[1].c_str());
    const size_t end_year   = atoi(args[2].c_str());
    auto         portfolio  = swr::parse_portfolio(args[3], false);
    auto         values     = swr::load_values(portfolio);
    const bool   log        = args[4] == "log";

    swr::TimeGraph graph(true);

    for (size_t i = 0; i < portfolio.size(); ++i) {
        graph.add_legend(swr::asset_to_string_percent(portfolio[i].asset));

        std::map<int64_t, float> results;

        float acc_value = 1000.0f;

        for (auto& value : values[i]) {
            if (value.year >= start_year) {
                const int64_t timestamp = (value.year - 1970) * 365 * 24 * 3600 + (value.month - 1) * 31 * 24 * 3600;
                results[timestamp]      = log ? logf(acc_value) : acc_value;
                acc_value *= value.value;
            }
            if (value.year > end_year) {
                break;
            }
        }

        graph.add_data(results);
    }

    return 0;
}

int data_time_graph_scenario_direct(const std::vector<std::string>& args) {
    if (args.size() < 4) {
        std::cout << "Not enough arguments for data_time_graph_direct\n";
        return 1;
    }

    const size_t start_year = atoi(args[1].c_str());
    const size_t end_year   = atoi(args[2].c_str());
    auto         portfolio  = swr::parse_portfolio(args[3], false);
    auto         values     = swr::load_values(portfolio);

    swr::TimeGraph graph(true);

    for (size_t i = 0; i < portfolio.size(); ++i) {
        graph.add_legend(swr::asset_to_string_percent(portfolio[i].asset));

        auto values = swr::load_value_direct(portfolio[i].asset);

        std::map<int64_t, float> results;

        for (auto& value : values) {
            if (value.year >= start_year) {
                const int64_t timestamp = (value.year - 1970) * 365 * 24 * 3600 + (value.month - 1) * 31 * 24 * 3600;
                results[timestamp]      = value.value;
            }

            if (value.year > end_year) {
                break;
            }
        }

        graph.add_data(results);
    }

    return 0;
}

int trinity_success_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for trinity_sheets\n";
        return 1;
    }

    const bool graph = command == "trinity_success_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    float portfolio_add = 25;
    if (args.size() > 7) {
        portfolio_add = atof(args[7].c_str());
    }

    float start_wr = 3.0f;
    if (args.size() > 8) {
        start_wr = atof(args[8].c_str());
    }

    float end_wr = 6.0f;
    if (args.size() > 9) {
        end_wr = atof(args[9].c_str());
    }

    float add_wr = 0.1f;
    if (args.size() > 10) {
        add_wr = atof(args[10].c_str());
    }

    if (args.size() > 11) {
        scenario.fees = atof(args[11].c_str()) / 100.0f;
    }

    if (args.size() > 12) {
        scenario.final_threshold = atof(args[12].c_str()) / 100.0f;
    }

    if (args.size() > 13) {
        scenario.final_inflation = args[13] == "true";
    }

    swr::configure_withdrawal_method(scenario, args, 14);

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    if (args.size() > 15) {
        const std::string& country = args[15];

        if (country == "switzerland") {
            auto exchange_data = swr::load_exchange("usd_chf");

            scenario.exchange_rates.resize(scenario.values.size());

            for (size_t i = 0; i < scenario.portfolio.size(); ++i) {
                scenario.exchange_rates[i] = exchange_data;
                if (scenario.portfolio[i].asset == "us_stocks") {
                    scenario.exchange_rates[i] = exchange_data;
                } else {
                    scenario.exchange_rates[i] = exchange_data;

                    for (auto& v : scenario.exchange_rates[i]) {
                        v.value = 1;
                    }
                }
            }
        } else {
            std::cout << "No support for country: " << country << "\n";
            return 1;
        }
    } else {
        swr::prepare_exchange_rates(scenario, "usd");
    }

    swr::Graph g(graph);
    g.title_ = std::format("Retirement Success Rate - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    g.set_extra(R"("legend_position": "bottom_left",)");

    if (!graph) {
        std::cout << "Portfolio";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            if (graph) {
                swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }
    } else if (total_allocation(scenario.portfolio) > 100.0f) {
        auto base = scenario.portfolio;

        scenario.portfolio.resize(1);

        for (size_t i = 0; i < base.size(); ++i) {
            scenario.portfolio[0].allocation = 100;
            scenario.portfolio[0].asset = base[i].asset;

            scenario.values         = swr::load_values(scenario.portfolio);
            scenario.inflation_data = swr::load_inflation(scenario.values, inflation);
            swr::prepare_exchange_rates(scenario, "usd");

            if (graph) {
                swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);
        if (graph) {
            swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int die_with_zero_scenario(const std::vector<std::string>& args) {
    if (args.size() < 8) {
        std::cout << "Not enough arguments for die_with_zero_graph\n";
        return 1;
    }

    swr::scenario scenario;

    scenario.years      = atoi(args[1].c_str());
    scenario.start_year = atoi(args[2].c_str());
    scenario.end_year   = atoi(args[3].c_str());
    scenario.portfolio  = swr::parse_portfolio(args[4], true);

    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    const uint32_t multiplier = atoi(args[7].c_str());

    const float portfolio_add = 25;
    const float start_wr      = 2.0f;
    const float end_wr        = 5.0f;
    const float add_wr        = 0.1f;

    if (args.size() > 8 && args[8] == "vpw") {
        scenario.wmethod = swr::WithdrawalMethod::VPW;
    } else {
        scenario.wmethod = swr::WithdrawalMethod::DIE_WITH_ZERO;
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g4(true, "Terminal Value (USD)", "bar-graph");
    g4.title_ = std::format("Terminal values - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    g4.set_extra(R"("legend_position": "right",)");

    swr::Graph g3(true, "Spending (USD)", "bar-graph");
    g3.title_ = std::format("Spending - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);

    swr::Graph g2(true, "Worst Duration (months)");
    g2.title_ = std::format("Worst Duration - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    g2.set_extra(R"("legend_position": "bottom_left",)");

    swr::Graph g1(true, "Success Rate (%)");
    g1.title_ = std::format("Retirement Success Rate - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    g1.set_extra(R"("legend_position": "bottom_left",)");

    auto multiple_floor = [&](swr::scenario scenario, bool spending) {
        g1.add_legend(swr::portfolio_to_string(scenario, true));
        g2.add_legend(swr::portfolio_to_string(scenario, true));

        cpp::default_thread_pool pool(2 * std::thread::hardware_concurrency());
        std::map<float, float>   results_g1;
        std::map<float, float>   results_g2;

        std::map<float, float> max_spending;
        std::map<float, float> min_spending;
        std::map<float, float> avg_spending;
        std::map<float, float> med_spending;

        std::map<float, float> min_tv;
        std::map<float, float> max_tv;
        std::map<float, float> avg_tv;
        std::map<float, float> med_tv;

        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            results_g1[wr]   = 0.0f;
            results_g2[wr]   = 0.0f;
            max_spending[wr] = 0.0f;
            min_spending[wr] = 0.0f;
            avg_spending[wr] = 0.0f;
            med_spending[wr] = 0.0f;
            max_tv[wr]       = 0.0f;
            min_tv[wr]       = 0.0f;
            avg_tv[wr]       = 0.0f;
            med_tv[wr]       = 0.0f;
        }

        std::atomic<bool> error = false;

        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            pool.do_task(
                    [&](float wr) {
                        auto my_scenario        = scenario;
                        my_scenario.dwz_floor   = (wr / 100.0f) * scenario.initial_value;
                        my_scenario.dwz_ceiling = ((multiplier * wr) / 100.0f) * scenario.initial_value;

                        auto res = swr::simulation(my_scenario);
                        if (res.error) {
                            error = false;
                            std::cout << "\n" << "ERROR: " << res.message << "\n";
                        } else {
                            results_g1[wr] = res.success_rate;
                            if (res.failures) {
                                results_g2[wr] = res.worst_duration;
                            } else {
                                results_g2[wr] = my_scenario.years * 12;
                            }

                            max_spending[wr] = res.spending_nominal.maximum;
                            min_spending[wr] = res.spending_nominal.minimum;
                            avg_spending[wr] = res.spending_nominal.average;
                            med_spending[wr] = res.spending_nominal.median;

                            max_tv[wr] = res.tv.best;
                            min_tv[wr] = res.tv.worst;
                            avg_tv[wr] = res.tv.average;
                            med_tv[wr] = res.tv.median;
                        }
                    },
                    wr);
        }

        pool.wait();

        if (!error) {
            g1.add_data(results_g1);
            g2.add_data(results_g2);

            if (spending) {
                g3.add_legend("MAX");
                g3.add_data(max_spending);

                g3.add_legend("MIN");
                g3.add_data(min_spending);

                g3.add_legend("AVG");
                g3.add_data(avg_spending);

                g3.add_legend("MED");
                g3.add_data(med_spending);

                g4.add_legend("MAX");
                g4.add_data(max_tv);

                g4.add_legend("MIN");
                g4.add_data(min_tv);

                g4.add_legend("AVG");
                g4.add_data(avg_tv);

                g4.add_legend("MED");
                g4.add_data(med_tv);
            }
        }
    };

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            multiple_floor(scenario, i == 100);
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);
        multiple_floor(scenario, true);
    }

    return 0;
}

int trinity_cash_graphs_scenario(const std::vector<std::string>& args) {
    if (args.size() < 4) {
        std::cout << "Not enough arguments for trinity_cash_graphs\n";
        return 1;
    }

    swr::scenario base_scenario;

    base_scenario.years      = atoi(args[1].c_str());
    base_scenario.start_year = atoi(args[2].c_str());
    base_scenario.end_year   = atoi(args[3].c_str());

    float portfolio_add = 25;
    if (args.size() > 4) {
        portfolio_add = atof(args[4].c_str());
    }

    float start_wr = 3.0f;
    if (args.size() > 5) {
        start_wr = atof(args[5].c_str());
    }

    float end_wr = 6.0f;
    if (args.size() > 6) {
        end_wr = atof(args[6].c_str());
    }

    float add_wr = 0.1f;
    if (args.size() > 7) {
        add_wr = atof(args[7].c_str());
    }

    base_scenario.fees      = 0.1f / 100.0f;
    base_scenario.rebalance = swr::parse_rebalance("yearly");
    base_scenario.wmethod   = swr::WithdrawalMethod::STANDARD;

    swr::Graph success_graph(true);
    success_graph.title_ = std::format("Trinity Study with Cash - {} Years - {}-{}", base_scenario.years, base_scenario.start_year, base_scenario.end_year);
    success_graph.set_extra(R"("legend_position": "bottom_left",)");

    swr::Graph tv_graph(true, "Average Terminal Value (USD)", "bar-graph");
    tv_graph.title_ = std::format("Terminal values with Cash - {} Years - {}-{}", base_scenario.years, base_scenario.start_year, base_scenario.end_year);
    tv_graph.set_extra(R"("legend_position": "right",)");

    swr::Graph duration_graph(true, "Worst Duration (months)", "line-graph");
    duration_graph.title_ = std::format("Worst duration with Cash - {} Years - {}-{}", base_scenario.years, base_scenario.start_year, base_scenario.end_year);
    duration_graph.set_extra(R"("legend_position": "right",)");

    swr::Graph quality_graph(true, "Quality (%)", "line-graph");
    quality_graph.title_ = std::format("Quality with Cash - {} Years - {}-{}", base_scenario.years, base_scenario.start_year, base_scenario.end_year);
    quality_graph.set_extra(R"("legend_position": "right",)");

    {
        auto scenario_bonds           = base_scenario;
        scenario_bonds.portfolio      = swr::parse_portfolio("us_bonds:0;us_stocks:0;", true);
        scenario_bonds.values         = swr::load_values(scenario_bonds.portfolio);
        scenario_bonds.inflation_data = swr::load_inflation(scenario_bonds.values, "us_inflation");
        swr::prepare_exchange_rates(scenario_bonds, "usd");

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario_bonds.portfolio[1].allocation = static_cast<float>(i);
            scenario_bonds.portfolio[0].allocation = static_cast<float>(100 - i);

            swr::multiple_wr_success_graph(success_graph, "", true, scenario_bonds, start_wr, end_wr, add_wr);
            swr::multiple_wr_avg_tv_graph(tv_graph, "", scenario_bonds, start_wr, end_wr, add_wr);
            swr::multiple_wr_duration_graph(duration_graph, "", true, scenario_bonds, start_wr, end_wr, add_wr);
            swr::multiple_wr_quality_graph(quality_graph, "", true, scenario_bonds, start_wr, end_wr, add_wr);
        }
    }

    {
        auto scenario_cash           = base_scenario;
        scenario_cash.portfolio      = swr::parse_portfolio("cash:0;us_stocks:0;", true);
        scenario_cash.values         = swr::load_values(scenario_cash.portfolio);
        scenario_cash.inflation_data = swr::load_inflation(scenario_cash.values, "us_inflation");
        swr::prepare_exchange_rates(scenario_cash, "usd");

        for (size_t i = 0; i <= 100 - portfolio_add; i += portfolio_add) {
            scenario_cash.portfolio[1].allocation = static_cast<float>(i);
            scenario_cash.portfolio[0].allocation = static_cast<float>(100 - i);

            swr::multiple_wr_success_graph(success_graph, "", true, scenario_cash, start_wr, end_wr, add_wr);
            swr::multiple_wr_avg_tv_graph(tv_graph, "", scenario_cash, start_wr, end_wr, add_wr);
            swr::multiple_wr_duration_graph(duration_graph, "", true, scenario_cash, start_wr, end_wr, add_wr);
            swr::multiple_wr_quality_graph(quality_graph, "", true, scenario_cash, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int trinity_duration_scenario(std::string_view command, const std::vector<std::string>& args) {
    const bool graph = command == "trinity_duration_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    swr::configure_withdrawal_method(scenario, args, 7);

    if (args.size() > 8) {
        scenario.fees = atof(args[8].c_str()) / 100.0f;
    }

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    const float portfolio_add = 25;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    if (!graph) {
        std::cout << "Portfolio";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    swr::Graph g(graph, "Worst Duration (months)");
    g.title_ = std::format("Retirement Worst Duration - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);

    if (total_allocation(scenario.portfolio) > 100.0f) {
        auto base = scenario.portfolio;

        scenario.portfolio.resize(1);

        for (size_t i = 0; i < base.size(); ++i) {
            scenario.portfolio[0].allocation = 100;
            scenario.portfolio[0].asset = base[i].asset;

            scenario.values         = swr::load_values(scenario.portfolio);
            scenario.inflation_data = swr::load_inflation(scenario.values, inflation);
            swr::prepare_exchange_rates(scenario, "usd");

            if (graph) {
                swr::multiple_wr_duration_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_duration_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }
    } else {
        if (scenario.portfolio.size() != 2) {
            std::cout << "trinity_duration needs 2 assets in the portfolio\n";
            return 1;
        }

        {
            for (size_t i = 0; i <= 100; i += portfolio_add) {
                scenario.portfolio[0].allocation = static_cast<float>(i);
                scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                if (graph) {
                    swr::multiple_wr_duration_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
                } else {
                    swr::multiple_wr_duration_sheets("", scenario, start_wr, end_wr, add_wr);
                }
            }
        }

        std::cout << "\n\n";

        {
            swr::Graph success_graph(graph);
            for (size_t i = 0; i <= 100; i += portfolio_add) {
                scenario.portfolio[0].allocation = static_cast<float>(i);
                scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                if (graph) {
                    swr::multiple_wr_success_graph(success_graph, "", true, scenario, start_wr, end_wr, add_wr);
                } else {
                    swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
                }
            }
        }
    }

    return 0;
}

int trinity_tv_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for trinity_sheets\n";
        return 1;
    }

    const bool graph = command == "trinity_tv_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    swr::configure_withdrawal_method(scenario, args, 7);

    if (args.size() > 8) {
        scenario.fees = atof(args[8].c_str()) / 100.0f;
    }

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.25f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph, "Value (USD)", "bar-graph");
    g.title_ = std::format("Terminal values - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);

    if (!graph) {
        std::cout << "Withdrawal Rate";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    if (total_allocation(scenario.portfolio) > 100.0f) {
        auto base = scenario.portfolio;

        scenario.portfolio.resize(1);

        for (size_t i = 0; i < base.size(); ++i) {
            scenario.portfolio[0].allocation = 100;
            scenario.portfolio[0].asset = base[i].asset;

            scenario.values         = swr::load_values(scenario.portfolio);
            scenario.inflation_data = swr::load_inflation(scenario.values, inflation);
            swr::prepare_exchange_rates(scenario, "usd");

            swr::multiple_wr_avg_tv_graph(g, "", scenario, start_wr, end_wr, add_wr);
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);

        if (graph) {
            swr::multiple_wr_tv_graph(g, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_tv_sheets(scenario, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int trinity_spending_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for trinity_sheets\n";
        return 1;
    }

    const bool graph = command == "trinity_spending_graph";

    swr::Graph g1(graph, "Average Spending (USD)", "bar-graph");
    swr::Graph g2(graph, "Spending Trends Years", "bar-graph");

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    swr::configure_withdrawal_method(scenario, args, 7);

    if (args.size() > 8) {
        scenario.fees = atof(args[8].c_str()) / 100.0f;
    }

    const float start_wr = 2.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    if (!graph) {
        std::cout << "Withdrawal Rate";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    swr::normalize_portfolio(scenario.portfolio);

    if (graph) {
        swr::multiple_wr_spending_graph(g1, scenario, start_wr, end_wr, add_wr);
        swr::multiple_wr_spending_trend_graph(g2, scenario, start_wr, end_wr, add_wr);

        std::cout << "\n";
        g1.flush();
        std::cout << "\n";
        g2.flush();
    } else {
        swr::multiple_wr_spending_sheets(scenario, start_wr, end_wr, add_wr);
    }

    return 0;
}

int income_scenario(const std::vector<std::string>& args) {
    if (args.size() < 10) {
        std::cout << "Not enough arguments for income_graph\n";
        return 1;
    }

    swr::scenario scenario;

    scenario.fees         = 0.001;
    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    if (total_allocation(scenario.portfolio) == 0.0f) {
        std::cout << "The Portfolio must be fixed\n";
        return 1;
    }

    float start_wr = atof(args[7].c_str());
    float end_wr   = atof(args[8].c_str());
    float add_wr   = atof(args[9].c_str());

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    scenario.extra_income = true;

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(true);

    swr::normalize_portfolio(scenario.portfolio);

    auto run = [&](const std::string_view title, float coverage) {
        scenario.extra_income_coverage = coverage;

        swr::multiple_wr_success_graph(g, title, false, scenario, start_wr, end_wr, add_wr);
    };

    run("0", 0.00f);
    run("5000", 0.05f);
    run("10000", 0.10f);
    run("20000", 0.20f);
    run("30000", 0.30f);
    run("40000", 0.40f);
    run("50000", 0.50f);

    return 0;
}

int social_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 11) {
        std::cout << "Not enough arguments for social_sheets\n";
        return 1;
    }

    const bool graph = command == "social_graph";

    swr::scenario scenario;

    scenario.fees         = 0.001;
    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    if (total_allocation(scenario.portfolio) == 0.0f) {
        std::cout << "The Portfolio must be fixed\n";
        return 1;
    }

    float start_wr = atof(args[7].c_str());
    float end_wr   = atof(args[8].c_str());
    float add_wr   = atof(args[9].c_str());

    scenario.social_security = true;
    scenario.social_delay    = atoi(args[10].c_str());

    swr::configure_withdrawal_method(scenario, args, 11);

    if (args.size() > 12) {
        scenario.initial_cash = atof(args[12].c_str());
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);

    if (!graph) {
        std::cout << "Coverage";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    swr::normalize_portfolio(scenario.portfolio);

    auto run = [&](const std::string_view title, float coverage) {
        scenario.social_coverage = coverage;
        if (graph) {
            swr::multiple_wr_success_graph(g, title, false, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets(title, scenario, start_wr, end_wr, add_wr);
        }
    };

    run("0%", 0.00f);
    run("5%", 0.05f);
    run("10%", 0.10f);
    run("20%", 0.20f);
    run("30%", 0.30f);
    run("40%", 0.40f);
    run("50%", 0.50f);

    return 0;
}

int social_pf_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 12) {
        std::cout << "Not enough arguments for social_pf_sheets\n";
        return 1;
    }

    const bool graph = command == "social_pf_graph";

    swr::scenario scenario;

    scenario.fees         = 0.001;
    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    if (total_allocation(scenario.portfolio) != 0.0f) {
        std::cout << "The Portfolio must be open\n";
        return 1;
    }

    const float start_wr = atof(args[7].c_str());
    const float end_wr   = atof(args[8].c_str());
    const float add_wr   = atof(args[9].c_str());

    scenario.social_security = true;
    scenario.social_delay    = atoi(args[10].c_str());
    auto base_coverage       = atof(args[11].c_str()) / 100.0f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);

    if (!graph) {
        std::cout << "Portfolio";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    for (size_t i = 0; i <= 100; i += 20) {
        scenario.portfolio[0].allocation = static_cast<float>(i);
        scenario.portfolio[1].allocation = static_cast<float>(100 - i);

        scenario.social_coverage = 0.0f;
        if (graph) {
            swr::multiple_wr_success_graph(g, swr::portfolio_to_string(scenario, false) + " - 0%", false, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets(swr::portfolio_to_string(scenario, false) + " - 0%", scenario, start_wr, end_wr, add_wr);
        }
        scenario.social_coverage = base_coverage;
        if (graph) {
            swr::multiple_wr_success_graph(g, swr::portfolio_to_string(scenario, false) + " -" + args[11] + "%", false, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets(swr::portfolio_to_string(scenario, false) + +" - " + args[11] + "%", scenario, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int current_wr_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for current_wr\n";
        return 1;
    }

    const bool graph = command == "current_wr_graph";

    swr::scenario scenario;

    scenario.wmethod      = swr::WithdrawalMethod::CURRENT;
    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);
    scenario.fees         = 0.001; // TER = 0.1%

    float portfolio_add = 25;

    float start_wr = 3.0f;
    float end_wr   = 6.0f;
    float add_wr   = 0.1f;

    if (args.size() > 7) {
        portfolio_add = atof(args[7].c_str());
    }

    if (args.size() > 8) {
        start_wr = atof(args[8].c_str());
    }

    if (args.size() > 9) {
        end_wr = atof(args[9].c_str());
    }

    if (args.size() > 10) {
        add_wr = atof(args[10].c_str());
    }

    if (args.size() > 11) {
        scenario.minimum = atoi(args[11].c_str()) / 100.0f;
    }

    if (args.size() > 12 && args[12] == "standard") {
        scenario.wmethod = swr::WithdrawalMethod::STANDARD;
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    if (!graph) {
        std::cout << "Portfolio";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    if (total_allocation(scenario.portfolio) == 0.0f) {
        swr::Graph success_graph(graph);
        swr::Graph withdrawn_graph(graph, "Money withdrawn per year");
        swr::Graph duration_graph(graph, "Worst Duration (months)");

        if (scenario.minimum == 0.0f) {
            duration_graph.title_ = withdrawn_graph.title_ = success_graph.title_ = std::format("Withdraw from current portfolio - {} Years", scenario.years);
        } else {
            duration_graph.title_ = withdrawn_graph.title_ = success_graph.title_ =
                    std::format("Withdraw from current portfolio (Min: {}%) - {} Years", args[11], scenario.years);
        }

        success_graph.set_extra(R"("legend_position": "bottom_left",)");
        withdrawn_graph.set_extra(R"("legend_position": "bottom_right",)");
        duration_graph.set_extra(R"("legend_position": "bottom_left",)");

        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            if (graph) {
                swr::multiple_wr_success_graph(success_graph, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }

        std::cout << '\n';

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            if (graph) {
                swr::multiple_wr_withdrawn_graph(withdrawn_graph, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_withdrawn_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }

        std::cout << '\n';

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            if (graph) {
                swr::multiple_wr_duration_graph(duration_graph, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_duration_sheets("", scenario, start_wr, end_wr, add_wr);
            }
        }
    } else {
        swr::Graph g(graph);
        swr::normalize_portfolio(scenario.portfolio);

        if (graph) {
            swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
        }
    }
    std::cout << "\n";

    return 0;
}

int rebalance_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 6) {
        std::cout << "Not enough arguments for rebalance_sheets\n";
        return 1;
    }

    const bool graph = command == "rebalance_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];

    const float start_wr = 3.0f;
    const float end_wr   = 6.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);
    g.title_ = swr::portfolio_to_blog_string(scenario, false) + " - " + std::to_string(scenario.years) + " Years - Rebalance method";
    g.set_extra(R"("legend_position": "bottom_left",)");

    if (!graph) {
        std::cout << "Rebalance";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    auto start = std::chrono::high_resolution_clock::now();

    swr::normalize_portfolio(scenario.portfolio);

    if (graph) {
        scenario.rebalance = swr::Rebalancing::NONE;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.rebalance = swr::Rebalancing::MONTHLY;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.rebalance = swr::Rebalancing::YEARLY;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);
    } else {
        scenario.rebalance = swr::Rebalancing::NONE;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.rebalance = swr::Rebalancing::MONTHLY;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.rebalance = swr::Rebalancing::YEARLY;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "\nComputed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s) \n\n";

    return 0;
}

int threshold_rebalance_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 6) {
        std::cout << "Not enough arguments for threshold_rebalance_sheets\n";
        return 1;
    }

    const bool graph = command == "threshold_rebalance_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], false);
    const auto& inflation = args[5];

    const float start_wr = 3.0f;
    const float end_wr   = 6.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);
    g.title_ = swr::portfolio_to_blog_string(scenario, false) + " - " + std::to_string(scenario.years) + " Years - Rebalance threshold";
    g.set_extra(R"("legend_position": "bottom_left",)");

    if (!graph) {
        std::cout << "Rebalance";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    auto start = std::chrono::high_resolution_clock::now();

    swr::normalize_portfolio(scenario.portfolio);

    scenario.rebalance = swr::Rebalancing::THRESHOLD;

    if (graph) {
        scenario.threshold = 0.01;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.02;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.05;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.10;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.25;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.50;
        swr::multiple_rebalance_graph(g, scenario, start_wr, end_wr, add_wr);
    } else {
        scenario.threshold = 0.01;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.02;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.05;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.10;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.25;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);

        scenario.threshold = 0.50;
        swr::multiple_rebalance_sheets(scenario, start_wr, end_wr, add_wr);
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "\nComputed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n\n";

    return 0;
}

int trinity_low_yield_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 8) {
        std::cout << "Not enough arguments for trinity_low_yield_sheets\n";
        return 1;
    }

    const bool graph = command == "trinity_low_yield_graph";

    swr::scenario scenario;

    scenario.years           = atoi(args[1].c_str());
    scenario.start_year      = atoi(args[2].c_str());
    scenario.end_year        = atoi(args[3].c_str());
    scenario.portfolio       = swr::parse_portfolio(args[4], true);
    const auto& inflation    = args[5];
    scenario.rebalance       = swr::parse_rebalance(args[6]);
    const float yield_adjust = atof(args[7].c_str());

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    const float portfolio_add = 10;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    auto real_scenario = scenario;

    swr::Graph g(graph);
    swr::Graph gp(graph && yield_adjust < 1.0f);

    g.set_extra(R"("ymax": 100, "legend_position": "bottom_left",)");
    gp.set_extra(R"("ymax": 100, "legend_position": "bottom_left",)");

    if (args[7] == "1.0") {
        g.title_ = "Success Rates with Historical Yields";
    } else {
        g.title_  = std::format("Success Rates with {}% of the Historical Yields", static_cast<uint32_t>(yield_adjust * 100));
        gp.title_ = std::format("Success Rates with {}% of the Historical Yields - Portfolios", static_cast<uint32_t>(yield_adjust * 100));
    }

    if (!graph) {
        std::cout << "Portfolio";
        for (float wr = start_wr; wr < end_wr + add_wr / 2.0f; wr += add_wr) {
            std::cout << ";" << wr << "%";
        }
        std::cout << "\n";
    }

    if (yield_adjust < 1.0f) {
        for (size_t i = 0; i < scenario.portfolio.size(); ++i) {
            if (scenario.portfolio[i].asset == "us_bonds") {
                for (auto& value : scenario.values[i]) {
                    // We must adjust only the part above 1.0f
                    value.value = 1.0f + (value.value - 1.0f) * yield_adjust;
                }

                break;
            }
        }
    }

    swr::prepare_exchange_rates(scenario, "usd");
    swr::prepare_exchange_rates(real_scenario, "usd");

    auto start = std::chrono::high_resolution_clock::now();

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 0; i <= 100; i += portfolio_add) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            real_scenario.portfolio[0].allocation = static_cast<float>(i);
            real_scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            if (g.enabled_) {
                swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
            } else {
                swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
            }

            if (gp.enabled_) {
                if (i == 60 || i == 40) {
                    swr::multiple_wr_success_graph(gp,
                                                   std::format("{} ({}%)", swr::portfolio_to_string(scenario, true), static_cast<uint32_t>(yield_adjust * 100)),
                                                   true,
                                                   scenario,
                                                   start_wr,
                                                   end_wr,
                                                   add_wr);
                    swr::multiple_wr_success_graph(
                            gp, std::format("{} ({}%)", swr::portfolio_to_string(scenario, true), 100), true, real_scenario, start_wr, end_wr, add_wr);
                }
            }
        }

    } else {
        swr::normalize_portfolio(scenario.portfolio);

        if (g.enabled_) {
            swr::multiple_wr_success_graph(g, "", true, scenario, start_wr, end_wr, add_wr);
        } else {
            swr::multiple_wr_success_sheets("", scenario, start_wr, end_wr, add_wr);
        }
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "\nComputed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n\n";

    if (gp.enabled_) {
        g.flush();
        std::cout << "\n\n";
    }

    return 0;
}

int times_graph_scenario(const std::vector<std::string>& args) {
    if (args.size() < 8) {
        std::cout << "Not enough arguments for times_graph\n";
        return 1;
    }

    swr::scenario scenario;

    scenario.years          = atoi(args[1].c_str());
    scenario.start_year     = atoi(args[2].c_str());
    scenario.end_year       = atoi(args[3].c_str());
    scenario.portfolio      = swr::parse_portfolio(args[4], true);
    const auto& inflation   = args[5];
    scenario.wmethod        = swr::WithdrawalMethod::STANDARD;
    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);
    scenario.rebalance      = swr::parse_rebalance(args[6]);
    scenario.wr             = 4.0f;
    const bool normalize    = args[7] == "true";
    const bool log          = args.size() > 8 ? (args[8] == "log") : false;
    const bool worst        = args.size() > 9 ? (args[9] == "worst") : false;

    std::cout << "Normalize: " << normalize << "\n";
    std::cout << "Log scale: " << log << "\n";
    std::cout << "Worst: " << worst << "\n";
    std::cout << "Portfolio: \n";

    for (auto& position : scenario.portfolio) {
        std::cout << " " << position.asset << ": " << position.allocation << "%\n";
    }

    std::cout << scenario << "\n";

    if (!swr::prepare_exchange_rates(scenario, "usd")) {
        std::cout << "Error with exchange rates\n";
        return 1;
    }

    swr::normalize_portfolio(scenario.portfolio);

    auto res = swr::simulation(scenario);

    if (res.error) {
        std::cout << "Simulation error: " << res.message << "\n";

        return 1;
    }

    std::cout << "Success rate: " << res.success_rate << "\n";

    std::vector<std::pair<int64_t, float>> raw_data;
    std::map<int64_t, float>               data;

    size_t i = 0;
    for (size_t current_year = scenario.start_year; current_year <= scenario.end_year - scenario.years; ++current_year) {
        for (size_t current_month = 1; current_month <= 12; ++current_month) {
            const auto    tv        = res.tv.values[i++];
            const int64_t timestamp = (current_year - 1970) * 365 * 24 * 3600 + (current_month - 1) * 31 * 24 * 3600;

            if (worst) {
                if (tv == 0.0f) {
                    data[timestamp] = log ? 13.0f : 20'000;
                } else {
                    data[timestamp] = 0.0f;
                }
            } else {
                raw_data.emplace_back(timestamp, tv);
            }
        }
    }

    if (!worst) {
        std::ranges::sort(raw_data, [](auto left, auto right) { return left.second > right.second; });
        raw_data.resize(raw_data.size() * 0.10);
        std::ranges::sort(raw_data, [](auto left, auto right) { return left.first < right.first; });

        auto first_timestamp = raw_data.front().first;
        auto last_timestamp  = raw_data.back().first;

        for (size_t current_year = scenario.start_year; current_year <= scenario.end_year - scenario.years; ++current_year) {
            for (size_t current_month = 1; current_month <= 12; ++current_month) {
                const int64_t timestamp = (current_year - 1970) * 365 * 24 * 3600 + (current_month - 1) * 31 * 24 * 3600;

                if (!normalize || (timestamp > first_timestamp && timestamp < last_timestamp)) {
                    if (std::ranges::find_if(raw_data, [timestamp](auto value) { return value.first == timestamp; }) == raw_data.end()) {
                        raw_data.emplace_back(timestamp, 0);
                    }
                }
            }
        }

        std::ranges::sort(raw_data, [](auto left, auto right) { return left.first < right.first; });

        for (const auto& [time, tv] : raw_data) {
            data[time] = log ? (tv == 0.0f ? 0.0f : logf(tv)) : tv;
        }
    }

    swr::TimeGraph graph(true, "Terminal Value (USD)", "line-graph");
    graph.add_data(data);

    return 0;
}

int selection_graph_scenario(const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for selection_graph\n";
        return 1;
    }

    swr::scenario scenario;

    scenario.years          = atoi(args[1].c_str());
    scenario.start_year     = atoi(args[2].c_str());
    scenario.end_year       = atoi(args[3].c_str());
    scenario.portfolio      = swr::parse_portfolio(args[4], true);
    const auto& inflation   = args[5];
    scenario.wmethod        = swr::WithdrawalMethod::STANDARD;
    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    const std::string& test = args[6];
    if (args[6] == "none") {
        scenario.rebalance = swr::parse_rebalance(args[6]);
    } else if (args[6] != "auto" && args[6] != "gp") {
        std::cout << "Invalid arguments for selection_graph\n";
        return 1;
    }

    std::cout << "Portfolio: \n";

    for (auto& position : scenario.portfolio) {
        std::cout << " " << position.asset << ": " << position.allocation << "%\n";
    }

    if (!swr::prepare_exchange_rates(scenario, "usd")) {
        std::cout << "Error with exchange rates\n";
        return 1;
    }

    swr::normalize_portfolio(scenario.portfolio);

    const float success_start_wr = 3.5f;
    const float success_end_wr   = 5.5f;
    const float add_wr           = 0.1f;

    swr::Graph success_graph(true);

    if (test == "none") {
        success_graph.title_ =
                std::format("Sell stocks or bonds - {} Years - {}-{}", scenario.years, scenario.portfolio[0].allocation, scenario.portfolio[1].allocation);

        scenario.wselection = swr::WithdrawalSelection::ALLOCATION;
        swr::multiple_wr_success_graph(success_graph, "Alloc", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.wselection = swr::WithdrawalSelection::BONDS;
        swr::multiple_wr_success_graph(success_graph, "Bonds", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.wselection = swr::WithdrawalSelection::STOCKS;
        swr::multiple_wr_success_graph(success_graph, "Stocks", true, scenario, success_start_wr, success_end_wr, add_wr);
    } else if (test == "auto") {
        success_graph.title_ =
                std::format("Rebalance or not - {} Years - {}-{}", scenario.years, scenario.portfolio[0].allocation, scenario.portfolio[1].allocation);

        scenario.rebalance  = swr::Rebalancing::NONE;
        scenario.wselection = swr::WithdrawalSelection::ALLOCATION;
        swr::multiple_wr_success_graph(success_graph, "Alloc/None", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.rebalance  = swr::Rebalancing::YEARLY;
        scenario.wselection = swr::WithdrawalSelection::ALLOCATION;
        swr::multiple_wr_success_graph(success_graph, "Alloc/Yearly", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.rebalance  = swr::Rebalancing::NONE;
        scenario.wselection = swr::WithdrawalSelection::BONDS;
        swr::multiple_wr_success_graph(success_graph, "Bonds/None", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.rebalance  = swr::Rebalancing::YEARLY;
        scenario.wselection = swr::WithdrawalSelection::BONDS;
        swr::multiple_wr_success_graph(success_graph, "Bonds/Yearly", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.rebalance  = swr::Rebalancing::NONE;
        scenario.wselection = swr::WithdrawalSelection::STOCKS;
        swr::multiple_wr_success_graph(success_graph, "Stocks/None", true, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.rebalance  = swr::Rebalancing::YEARLY;
        scenario.wselection = swr::WithdrawalSelection::STOCKS;
        swr::multiple_wr_success_graph(success_graph, "Stocks/Yearly", true, scenario, success_start_wr, success_end_wr, add_wr);
    } else if (test == "gp") {
        success_graph.title_ =
                std::format("Which glidepath - {} Years - {}-{}", scenario.years, scenario.portfolio[0].allocation, scenario.portfolio[1].allocation);

        scenario.rebalance = swr::parse_rebalance("none");

        scenario.wselection = swr::WithdrawalSelection::ALLOCATION;
        swr::multiple_wr_success_graph(success_graph, "Alloc", false, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.wselection = swr::WithdrawalSelection::BONDS;
        swr::multiple_wr_success_graph(success_graph, "Bonds", false, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.glidepath = true;
        scenario.gp_goal   = 100.0f;

        scenario.gp_pass = 0.2;
        swr::multiple_wr_success_graph(
                success_graph, std::format("{}%-100% +0.2", scenario.portfolio[0].allocation), false, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.gp_pass = 0.3;
        swr::multiple_wr_success_graph(
                success_graph, std::format("{}%-100% +0.3", scenario.portfolio[0].allocation), false, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.gp_pass = 0.4;
        swr::multiple_wr_success_graph(
                success_graph, std::format("{}%-100% +0.4", scenario.portfolio[0].allocation), false, scenario, success_start_wr, success_end_wr, add_wr);

        scenario.gp_pass = 0.5;
        swr::multiple_wr_success_graph(
                success_graph, std::format("{}%-100% +0.5", scenario.portfolio[0].allocation), false, scenario, success_start_wr, success_end_wr, add_wr);
    }

    success_graph.flush();
    std::cout << "\n\n";

    return 0;
}

int trinity_cash_graph_scenario(std::string_view command, const std::vector<std::string>& args) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for trinity_cash\n";
        return 1;
    }

    const bool graph = command == "trinity_cash_graph";

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    float portfolio_add = 25;
    if (args.size() > 7) {
        portfolio_add = atof(args[7].c_str());
    }

    float wr = 4.0f;
    if (args.size() > 8) {
        wr = atof(args[8].c_str());
    }

    scenario.cash_simple = true;
    if (args.size() > 9) {
        scenario.cash_simple = args[9] == "true";
    }

    bool compare = false;
    if (args.size() > 10) {
        compare = args[10] == "true";
    }

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph success_graph(graph);
    success_graph.xtitle_ = "Months of cash";
    if (compare) {
        success_graph.title_ = std::format("Cash Cushion vs Lower WR - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else if (scenario.cash_simple) {
        success_graph.title_ = std::format("Simple Cash Cushion - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else {
        success_graph.title_ = std::format("Smart Cash Cushion - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    }

    auto start = std::chrono::high_resolution_clock::now();

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        if (!graph) {
            std::cout << "Portfolio";

            for (size_t i = 0; i <= 100; i += portfolio_add) {
                scenario.portfolio[0].allocation = static_cast<float>(i);
                scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                std::cout << ";";

                for (auto& position : scenario.portfolio) {
                    if (position.allocation > 0) {
                        std::cout << position.allocation << "% " << position.asset << " ";
                    }
                }
            }

            if (compare) {
                for (size_t i = 0; i <= 100; i += portfolio_add) {
                    scenario.portfolio[0].allocation = static_cast<float>(i);
                    scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                    std::cout << ";";

                    for (auto& position : scenario.portfolio) {
                        if (position.allocation > 0) {
                            std::cout << position.allocation << "% " << position.asset << " ";
                        }
                    }
                }
            }

            std::cout << "\n";
        }

        const float withdrawal = (wr / 100.0f) * scenario.initial_value;

        std::array<std::vector<swr::results>, 61> all_results{};
        std::array<std::vector<swr::results>, 61> all_compare_results{};

        cpp::default_thread_pool pool(std::thread::hardware_concurrency());

        for (size_t M = 0; M <= 60; ++M) {
            pool.do_task(
                    [&](size_t m) {
                        auto my_scenario = scenario;

                        my_scenario.wr           = wr;
                        my_scenario.initial_cash = m * ((scenario.initial_value * (my_scenario.wr / 100.0f)) / 12);

                        for (size_t i = 0; i <= 100; i += portfolio_add) {
                            my_scenario.portfolio[0].allocation = static_cast<float>(i);
                            my_scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                            all_results[m].push_back(swr::simulation(my_scenario));
                        }

                        if (compare) {
                            const float total        = scenario.initial_value + m * (withdrawal / 12.0f);
                            my_scenario.wr           = 100.0f * (withdrawal / total);
                            my_scenario.initial_cash = 0;

                            for (size_t i = 0; i <= 100; i += portfolio_add) {
                                my_scenario.portfolio[0].allocation = static_cast<float>(i);
                                my_scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                                all_compare_results[m].push_back(swr::simulation(my_scenario));
                            }
                        }
                    },
                    M);
        }

        pool.wait();

        if (graph) {
            for (size_t i = 0, j = 0; i <= 100; i += portfolio_add, j++) {
                auto my_scenario = scenario;

                my_scenario.portfolio[0].allocation = static_cast<float>(i);
                my_scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                if (compare) {
                    success_graph.add_legend(swr::portfolio_to_string(my_scenario, true) + " CC");
                } else {
                    success_graph.add_legend(swr::portfolio_to_string(my_scenario, true));
                }

                std::map<float, float> results;

                for (size_t m = 0; m <= 60; ++m) {
                    results[m] = all_results.at(m).at(j).success_rate;
                }

                success_graph.add_data(results);
            }

            if (compare) {
                for (size_t i = 0, j = 0; i <= 100; i += portfolio_add, j++) {
                    auto my_scenario = scenario;

                    my_scenario.portfolio[0].allocation = static_cast<float>(i);
                    my_scenario.portfolio[1].allocation = static_cast<float>(100 - i);

                    success_graph.add_legend(swr::portfolio_to_string(my_scenario, true) + " WR");

                    std::map<float, float> results;

                    for (size_t m = 0; m <= 60; ++m) {
                        results[m] = all_compare_results.at(m).at(j).success_rate;
                    }

                    success_graph.add_data(results);
                }
            }
        } else {
            for (size_t m = 0; m <= 60; ++m) {
                std::cout << m;

                for (auto& results : all_results[m]) {
                    std::cout << ';' << results.success_rate;
                }

                if (compare) {
                    for (auto& results : all_compare_results[m]) {
                        std::cout << ';' << results.success_rate;
                    }
                }

                std::cout << "\n";
            }
        }

    } else {
        swr::normalize_portfolio(scenario.portfolio);

        std::cout << "Portfolio; ";

        for (auto& position : scenario.portfolio) {
            if (position.allocation > 0) {
                std::cout << position.allocation << "% " << position.asset << " ";
            }
        }

        std::cout << "\n";

        for (size_t m = 0; m <= 60; ++m) {
            scenario.initial_cash = m * ((scenario.initial_value * (scenario.wr / 100.0f)) / 12);
            auto results          = swr::simulation(scenario);
            std::cout << m << ';' << results.success_rate;
            std::cout << "\n";
        }
    }

    auto end      = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "Computed " << swr::simulations_ran() << " withdrawal rates in " << duration << "ms (" << 1000 * (swr::simulations_ran() / duration)
              << "/s)\n";

    return 0;
}

int method_success_scenario(const std::vector<std::string>& args, bool mc) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for method_success_graph\n";
        return 1;
    }

    const bool graph = true;

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);
    if (mc) {
        g.title_ = std::format("Monte Carlo simulations - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else {
        g.title_ = std::format("Backtesting vs Bootstrapping - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    }
    g.set_extra(R"("legend_position": "bottom", "ymax": 100, "ymin": 60, )");

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 80; i <= 100; i += 20) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            scenario.simulation = swr::Simulation::BACKTESTING;
            swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Backtesting", true, scenario, start_wr, end_wr, add_wr);

            scenario.simulation = swr::Simulation::BOOTSTRAPPING;
            swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Bootstrapping", true, scenario, start_wr, end_wr, add_wr);

            if (mc) {
                scenario.simulation = swr::Simulation::MONTE_CARLO;
                swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Monte Carlo", true, scenario, start_wr, end_wr, add_wr);
            }
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);

        scenario.simulation = swr::Simulation::BACKTESTING;
        swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Backtesting", true, scenario, start_wr, end_wr, add_wr);

        scenario.simulation = swr::Simulation::BOOTSTRAPPING;
        swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Bootstrapping", true, scenario, start_wr, end_wr, add_wr);

        if (mc) {
            scenario.simulation = swr::Simulation::MONTE_CARLO;
            swr::multiple_wr_success_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Monte Carlo", true, scenario, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int method_duration_scenario(const std::vector<std::string>& args, bool mc) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for method_duration_graph\n";
        return 1;
    }

    const bool graph = true;

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph, "Worst duration (months)");
    if (mc) {
        g.title_ = std::format("Monte Carlo simulations - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else {
        g.title_ = std::format("Backtesting vs Bootstrapping - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    }
    g.set_extra(R"("legend_position": "bottom", "ymax": 600, "ymin": 0, )");

    if (total_allocation(scenario.portfolio) == 0.0f) {
        if (scenario.portfolio.size() != 2) {
            std::cout << "Portfolio allocation cannot be zero!\n";
            return 1;
        }

        for (size_t i = 80; i <= 100; i += 20) {
            scenario.portfolio[0].allocation = static_cast<float>(i);
            scenario.portfolio[1].allocation = static_cast<float>(100 - i);

            scenario.simulation = swr::Simulation::BACKTESTING;
            swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Backtesting", true, scenario, start_wr, end_wr, add_wr);

            scenario.simulation = swr::Simulation::BOOTSTRAPPING;
            swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Bootstrapping", true, scenario, start_wr, end_wr, add_wr);

            if (mc) {
                scenario.simulation = swr::Simulation::MONTE_CARLO;
                swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Monte Carlo", true, scenario, start_wr, end_wr, add_wr);
            }
        }
    } else {
        swr::normalize_portfolio(scenario.portfolio);

        scenario.simulation = swr::Simulation::BACKTESTING;
        swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Backtesting", true, scenario, start_wr, end_wr, add_wr);

        scenario.simulation = swr::Simulation::BOOTSTRAPPING;
        swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Bootstrapping", true, scenario, start_wr, end_wr, add_wr);

        if (mc) {
            scenario.simulation = swr::Simulation::BOOTSTRAPPING;
            swr::multiple_wr_duration_graph(g, swr::portfolio_to_blog_string(scenario, true) + " - Monte Carlo", true, scenario, start_wr, end_wr, add_wr);
        }
    }

    return 0;
}

int method_tv_scenario(const std::vector<std::string>& args, bool mc) {
    if (args.size() < 7) {
        std::cout << "Not enough arguments for method_tv_graph\n";
        return 1;
    }

    const bool graph = true;

    swr::scenario scenario;

    scenario.years        = atoi(args[1].c_str());
    scenario.start_year   = atoi(args[2].c_str());
    scenario.end_year     = atoi(args[3].c_str());
    scenario.portfolio    = swr::parse_portfolio(args[4], true);
    const auto& inflation = args[5];
    scenario.rebalance    = swr::parse_rebalance(args[6]);

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph, "Value (USD)", "bar-graph");
    if (mc) {
        g.title_ = std::format("Monte Carlo simulations - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else {
        g.title_ = std::format("Backtesting vs Bootstrapping - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    }
    g.set_extra(R"("legend_position": "bottom", "ymin": 8000, )");

    swr::normalize_portfolio(scenario.portfolio);

    scenario.simulation = swr::Simulation::BACKTESTING;
    swr::multiple_wr_avg_tv_graph(g, "Backtesting", scenario, start_wr, end_wr, add_wr);

    scenario.simulation = swr::Simulation::BOOTSTRAPPING;
    swr::multiple_wr_avg_tv_graph(g, "Bootstrapping", scenario, start_wr, end_wr, add_wr);

    if (mc) {
        scenario.simulation = swr::Simulation::MONTE_CARLO;
        swr::multiple_wr_avg_tv_graph(g, "Monte Carlo", scenario, start_wr, end_wr, add_wr);
    }

    return 0;
}

int periods_success_scenario(bool mc) {
    const bool graph = true;

    swr::scenario scenario;

    scenario.simulation   = mc ? swr::Simulation::MONTE_CARLO : swr::Simulation::BOOTSTRAPPING;
    scenario.years        = 50;
    scenario.start_year   = 1875;
    scenario.end_year     = 2025;
    scenario.portfolio    = swr::parse_portfolio("us_stocks:100;", true);
    const auto& inflation = "us_inflation";
    scenario.rebalance    = swr::parse_rebalance("yearly");

    const float start_wr = 3.0f;
    const float end_wr   = 5.0f;
    const float add_wr   = 0.1f;

    scenario.values         = swr::load_values(scenario.portfolio);
    scenario.inflation_data = swr::load_inflation(scenario.values, inflation);

    swr::prepare_exchange_rates(scenario, "usd");

    swr::Graph g(graph);
    if (mc) {
        g.title_ = std::format("Monte Carlo short periods - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    } else {
        g.title_ = std::format("Bootstrapping short periods - {} Years - {}-{}", scenario.years, scenario.start_year, scenario.end_year);
    }
    g.set_extra(R"("legend_position": "bottom", "ymax": 100, "ymin": 60, )");

    if (mc) {
        scenario.start_year = 1875;
        scenario.end_year   = 1900;
        swr::multiple_wr_success_graph(g, "1875-1900", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1900;
        scenario.end_year   = 1925;
        swr::multiple_wr_success_graph(g, "1900-1925", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1925;
        scenario.end_year   = 1950;
        swr::multiple_wr_success_graph(g, "1925-1950", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1950;
        scenario.end_year   = 1975;
        swr::multiple_wr_success_graph(g, "1950-1975", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1975;
        scenario.end_year   = 2000;
        swr::multiple_wr_success_graph(g, "1975-2000", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 2000;
        scenario.end_year   = 2025;
        swr::multiple_wr_success_graph(g, "2000-2025", true, scenario, start_wr, end_wr, add_wr);
    } else {
        scenario.start_year = 1875;
        scenario.end_year   = 1925;
        swr::multiple_wr_success_graph(g, "1875-1925", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1925;
        scenario.end_year   = 1975;
        swr::multiple_wr_success_graph(g, "1925-1975", true, scenario, start_wr, end_wr, add_wr);

        scenario.start_year = 1975;
        scenario.end_year   = 2025;
        swr::multiple_wr_success_graph(g, "1975-2025", true, scenario, start_wr, end_wr, add_wr);
    }

    return 0;
}

} // namespace

int main(int argc, const char* argv[]) {
    auto args = swr::parse_args(argc, argv);

    if (args.empty()) {
        std::cout << "Error: Not enough arguments.\n";
        print_general_help();
        return 1;
    } else {
        const auto& command = args[0];

        if (command == "fixed") {
            return fixed_scenario(args, swr::Simulation::BACKTESTING);
        } else if (command == "fixed_boot") {
            return fixed_scenario(args, swr::Simulation::BOOTSTRAPPING);
        } else if (command == "fixed_mc") {
            return fixed_scenario(args, swr::Simulation::MONTE_CARLO);
        } else if (command == "swr") {
            return single_swr_scenario(args);
        } else if (command == "multiple_wr") {
            return multiple_swr_scenario(args);
        } else if (command == "withdraw_frequency" || command == "withdraw_frequency_graph") {
            return withdraw_frequency_scenario(command, args);
        } else if (command == "frequency") {
            return frequency_scenario(args);
        } else if (command == "analysis") {
            return analysis_scenario(args);
        } else if (command == "portfolio_analysis") {
            return portfolio_analysis_scenario(args);
        } else if (command == "allocation") {
            return allocation_scenario();
        } else if (command == "term") {
            return term_scenario(args);
        } else if (command == "glidepath" || command == "glidepath_graph" || command == "reverse_glidepath" || command == "reverse_glidepath_graph") {
            return glidepath_scenario(command, args);
        } else if (command == "failsafe" || command == "failsafe_graph") {
            return failsafe_scenario(command, args);
        } else if (command == "data_graph") {
            return data_graph_scenario(args);
        } else if (command == "data_time_graph") {
            return data_time_graph_scenario(args);
        } else if (command == "data_time_graph_direct") {
            return data_time_graph_scenario_direct(args);
        } else if (command == "trinity_success_sheets" || command == "trinity_success_graph") {
            return trinity_success_scenario(command, args);
        } else if (command == "die_with_zero_graph") {
            return die_with_zero_scenario(args);
        } else if (command == "trinity_cash_graphs") {
            return trinity_cash_graphs_scenario(args);
        } else if (command == "trinity_duration_sheets" || command == "trinity_duration_graph") {
            return trinity_duration_scenario(command, args);
        } else if (command == "trinity_tv_sheets" || command == "trinity_tv_graph") {
            return trinity_tv_scenario(command, args);
        } else if (command == "trinity_spending_sheets" || command == "trinity_spending_graph") {
            return trinity_spending_scenario(command, args);
        } else if (command == "social_sheets" || command == "social_graph") {
            return social_scenario(command, args);
        } else if (command == "social_pf_sheets" || command == "social_pf_graph") {
            return social_pf_scenario(command, args);
        } else if (command == "income_graph") {
            return income_scenario(args);
        } else if (command == "current_wr" || command == "current_wr_graph") {
            return current_wr_scenario(command, args);
        } else if (command == "rebalance_sheets" || command == "rebalance_graph") {
            return rebalance_scenario(command, args);
        } else if (command == "threshold_rebalance_sheets" || command == "threshold_rebalance_graph") {
            return threshold_rebalance_scenario(command, args);
        } else if (command == "trinity_low_yield_sheets" || command == "trinity_low_yield_graph") {
            return trinity_low_yield_scenario(command, args);
        } else if (command == "flexibility_graph") {
            return swr::flexibility_graph_scenario(args);
        } else if (command == "flexibility_auto_graph") {
            return swr::flexibility_auto_graph_scenario(args);
        } else if (command == "selection_graph") {
            return selection_graph_scenario(args);
        } else if (command == "trinity_cash" || command == "trinity_cash_graph") {
            return trinity_cash_graph_scenario(command, args);
        } else if (command == "times_graph") {
            return times_graph_scenario(args);
        } else if (command == "method_success_graph") {
            return method_success_scenario(args, false);
        } else if (command == "method_success_graph_mc") {
            return method_success_scenario(args, true);
        } else if (command == "method_duration_graph") {
            return method_duration_scenario(args, false);
        } else if (command == "method_duration_graph_mc") {
            return method_duration_scenario(args, true);
        } else if (command == "method_tv_graph") {
            return method_tv_scenario(args, false);
        } else if (command == "method_tv_graph_mc") {
            return method_tv_scenario(args, true);
        } else if (command == "periods_success_graph") {
            return periods_success_scenario(false);
        } else if (command == "periods_success_graph_mc") {
            return periods_success_scenario(true);
        } else if (command == "cape_graph") {
            return cape_graph_scenario(args);
        } else if (command == "server") {
            return swr::server(args);
        } else {
            std::cout << "Unhandled command \"" << command << "\"\n";
            return 1;
        }
    }

    return 0;
}
