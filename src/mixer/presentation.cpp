#include "mixer/presentation.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <format>
#include <numeric>

namespace shatter::mixer::presentation {
namespace {
// Use the same C++20 display-width rules for measuring, wrapping and
// padding UTF-8 text. Padding to the byte count gives the excess byte count.
std::size_t columns(std::string_view value)
{
    if (value.empty()) return 0;
    return 2 * value.size() - std::formatted_size("{:<{}}", value, value.size());
}

std::string clean_cell(std::string value)
{
    for (char& c : value)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return value;
}

std::vector<std::string> split_line(std::string_view text, std::size_t width)
{
    std::vector<std::string> lines;
    while (!text.empty()) {
        auto line = std::format("{:.{}}", text, width);
        if (line.empty()) {
            // A double-width character cannot fit in one terminal cell.
            text.remove_prefix(std::format("{:.2}", text).size());
            lines.emplace_back("?");
            continue;
        }
        if (line.size() < text.size() && text[line.size()] != ' ') {
            const auto space = line.rfind(' ');
            if (space != std::string::npos && space != 0) line.resize(space);
        }
        text.remove_prefix(line.size());
        while (text.starts_with(' ')) text.remove_prefix(1);
        lines.push_back(std::move(line));
    }
    return lines;
}
} // namespace

std::string wrap_text(std::string_view text, std::size_t width)
{
    if (!width) return std::string(text);
    std::string result;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        if (line.size() <= width || columns(line) <= width) result += line;
        else {
            bool first = true;
            for (const auto& part : split_line(line, width)) {
                if (!first) result += '\n';
                result += part;
                first = false;
            }
        }
        if (end == std::string_view::npos) break;
        result += '\n';
        text.remove_prefix(end + 1);
    }
    return result;
}

std::string fit_column(std::string_view value, std::size_t width)
{
    if (columns(value) <= width) return std::string(value);
    if (width < 4) return std::format("{:.{}}", value, width);
    return std::format("{:.{}}...", value, width - 3);
}

static void append_table_border(std::ostringstream& table, const std::vector<std::size_t>& widths, bool compact)
{
    table << '+';
    for (const std::size_t width : widths) table << std::string(width + (compact ? 0 : 2), '-') << '+';
    table << '\n';
}

void append_table(std::ostringstream& table, const std::vector<std::string>& headers,
                  const std::vector<TableRow>& rows, const std::vector<std::size_t>& maximum_widths,
                  std::size_t terminal_width, const std::vector<std::size_t>& minimum_widths)
{
    std::vector<std::size_t> widths(headers.size(), 1);
    std::vector<std::size_t> minimum(headers.size(), 1);
    for (std::size_t i = 0; i < headers.size(); ++i) {
        widths[i] = columns(headers[i]);
        for (const auto& row : rows) {
            if (i >= row.size()) continue;
            widths[i] = std::max(widths[i], columns(row[i]));
        }
        if (!terminal_width) widths[i] = std::min(widths[i], maximum_widths[i]);
        minimum[i] = std::min(widths[i], i < minimum_widths.size() ? minimum_widths[i] : 12);
    }

    // Reserve borders and padding, then reduce the widest flexible column.
    const auto min_cells = std::accumulate(minimum.begin(), minimum.end(), std::size_t{0});
    const bool compact = terminal_width && min_cells + 1 + 3 * widths.size() > terminal_width;
    const auto overhead = 1 + (compact ? 1 : 3) * widths.size();
    if (terminal_width && min_cells + overhead > terminal_width) {
        std::size_t label_width = 0;
        for (const auto& header : headers) label_width = std::max(label_width, columns(header));
        const bool inline_labels = terminal_width >= label_width + 2 + 24;
        const auto indent = inline_labels ? label_width + 2 : std::min<std::size_t>(2, terminal_width - 1);
        for (const auto& row : rows) {
            table << std::string(terminal_width, '-') << '\n';
            for (std::size_t i = 0; i < std::min(headers.size(), row.size()); ++i) {
                if (row[i].empty()) continue;
                if (inline_labels) table << std::format("{:<{}}  ", headers[i], label_width);
                else table << wrap_text(headers[i], terminal_width) << '\n';
                bool first = true;
                for (const auto& line : split_line(clean_cell(row[i]), terminal_width - indent)) {
                    if (!inline_labels || !first) table << std::string(indent, ' ');
                    table << line << '\n';
                    first = false;
                }
            }
        }
        return;
    }
    auto total = std::accumulate(widths.begin(), widths.end(), overhead);
    while (terminal_width && total > terminal_width) {
        std::size_t widest = widths.size();
        for (std::size_t i = 0; i < widths.size(); ++i) {
            if (widths[i] > minimum[i] && (widest == widths.size() || widths[i] > widths[widest]))
                widest = i;
        }
        --widths[widest];
        --total;
    }
    const auto print = [&](const TableRow& row) {
        std::vector<std::vector<std::string>> cells(widths.size());
        std::size_t height = 1;
        for (std::size_t i = 0; i < std::min(widths.size(), row.size()); ++i) {
            const auto value = clean_cell(row[i]);
            if (terminal_width) cells[i] = split_line(value, widths[i]);
            else cells[i].push_back(fit_column(value, widths[i]));
            height = std::max(height, cells[i].size());
        }
        for (std::size_t line = 0; line < height; ++line) {
            table << '|';
            for (std::size_t i = 0; i < widths.size(); ++i) {
                const std::string_view part = line < cells[i].size() ? std::string_view(cells[i][line]) : std::string_view{};
                if (!compact) table << ' ';
                table << std::format("{:<{}}", part, widths[i]) << (compact ? "|" : " |");
            }
            table << '\n';
        }
    };
    append_table_border(table, widths, compact);
    print(headers);
    append_table_border(table, widths, compact);
    for (const auto& row : rows) print(row);
    append_table_border(table, widths, compact);
}

std::string peak_bar(float peak_dbfs, int width)
{
    if (width < 2) return {};
    constexpr float target = -18.0F;
    const int cells = width - 1;
    const int below = std::lround(cells * (target + 60) / 60);
    const int above = cells - below;
    const float peak = std::clamp(peak_dbfs, -60.0F, 0.0F);
    const int low = std::lround(below * (std::min(peak, target) + 60) / (target + 60));
    const int high = above && peak > target ? std::max(1, int(std::lround(above * (peak - target) / -target))) : 0;
    return std::string(low, '%') + std::string(below - low, '.') + "|" +
           std::string(high, '#') + std::string(above - high, '.');
}

float gain_db(float linear)
{
    return linear <= 0.0F ? -60.0F : std::max(-60.0F, 20.0F * std::log10(linear));
}

std::string format_gain(float linear)
{
    std::ostringstream value;
    value << std::fixed << std::setprecision(1) << gain_db(linear) << " dB";
    return value.str();
}

std::string format_fader_position(float linear, std::size_t terminal_width)
{
    const float decibels = gain_db(linear);
    const float normalized = std::clamp((decibels - kMinimumGainDb) /
        (kMaximumGainDb - kMinimumGainDb), 0.0F, 1.0F);
    const bool compact = terminal_width && terminal_width < 72;
    const auto track_width = compact ? std::clamp<int>(static_cast<int>(terminal_width) - 36, 5, 25) : 25;
    const auto marker = static_cast<std::size_t>(std::lround(normalized * (track_width - 1)));
    std::string track(track_width, '-');
    track[marker] = 'O';

    std::ostringstream position;
    if (!compact) position << "-inf |" << track << "| +12.0 dB  ";
    else if (terminal_width >= 36) position << '[' << track << "] ";
    if (linear <= 0.0F || decibels <= kMinimumGainDb) position << "-inf";
    else position << format_gain(linear);
    return position.str();
}


} // namespace shatter::mixer::presentation
