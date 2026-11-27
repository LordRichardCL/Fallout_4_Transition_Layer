#include "pch.h"
#include "csv.hpp"
#include "csv_loader.hpp"   // split_csv_line (quote-aware)

#include <fstream>
#include <sstream>
#include <algorithm>

// Read a CSV file into a vector of rows (map column -> value)
std::vector<std::unordered_map<std::string, std::string>> read_csv(const std::string& path)
{
    std::ifstream file(path);
    std::vector<std::unordered_map<std::string, std::string>> rows;

    if (!file.is_open()) {
        return rows; // return empty if file can't be opened
    }

    std::string headerLine;
    if (!std::getline(file, headerLine)) {
        return rows; // no header line
    }

    // Parse header columns (quote-aware: csvbuilder quotes every field and
    // the Mods column contains commas).
    const std::vector<std::string> headers = split_csv_line(headerLine);

    // Parse each subsequent line
    std::string line;
    while (std::getline(file, line)) {
        const std::vector<std::string> values = split_csv_line(line);
        std::unordered_map<std::string, std::string> row;

        for (std::size_t col = 0; col < values.size() && col < headers.size(); ++col)
            row[headers[col]] = values[col];

        if (!row.empty()) {
            rows.push_back(std::move(row));
        }
    }

    return rows;
}
