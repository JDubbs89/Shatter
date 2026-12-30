#include "mixer/presentation.hpp"

#include <gtest/gtest.h>

namespace shatter::mixer::presentation {
namespace {

TEST(Presentation, MeterTargetIsFixedAtMinusEighteen)
{
    EXPECT_EQ(peak_bar(-60, 11), ".......|...");
    EXPECT_EQ(peak_bar(-18, 11), "%%%%%%%|...");
    EXPECT_EQ(peak_bar(-17.9F, 11), "%%%%%%%|#..");
    EXPECT_EQ(peak_bar(3, 11), "%%%%%%%|###");
    for (int width = 18; width <= 48; ++width) {
        EXPECT_EQ(peak_bar(-90, width).size(), width);
        EXPECT_EQ(peak_bar(0, width).find('|'), peak_bar(-24, width).find('|'));
    }
}

TEST(Presentation, KeepsDeviceSelectorsIntactAcrossWindowSizes)
{
    const std::string id = "device-0123456789abcdef";
    const TableRow headers{"Output channel", "Output identity", "Type", "Gain", "Mute", "Assigned destinations"};
    const TableRow row{"Headphone Monitor", "shatter.output.1", "playback", "-12.0 dB", "yes",
                       id + " (Long Wireless Headphone Name)"};
    for (std::size_t width = 26; width <= 180; ++width) {
        SCOPED_TRACE(width);
        std::ostringstream table;
        append_table(table, headers, {row}, std::vector<std::size_t>(6, kUnboundedColumn),
                     width, {12, 16, 8, 8, 4, 23});
        EXPECT_NE(table.str().find(id), std::string::npos);
        EXPECT_NE(table.str().find("-12.0 dB"), std::string::npos);
        std::istringstream lines(table.str());
        std::string line;
        while (std::getline(lines, line)) EXPECT_LE(line.size(), width) << line;
    }
}

TEST(Presentation, WrapsUnicodeAndSanitizesEmbeddedControls)
{
    EXPECT_EQ(wrap_text("日本語", 4), "日本\n語");
    EXPECT_EQ(wrap_text("e\xcc\x81x", 1), "e\xcc\x81\nx");
    EXPECT_EQ(fit_column("日本語", 5), "日...");
    std::ostringstream table;
    append_table(table, {"Name"}, {{"日本"}, {"A\tB\nC"}}, {kUnboundedColumn}, 24);
    EXPECT_NE(table.str().find("| 日本  |"), std::string::npos);
    EXPECT_NE(table.str().find("| A B C |"), std::string::npos);
}

TEST(Presentation, RedirectedRowsStayOnOneLine)
{
    std::ostringstream table;
    const std::string name(120, 'x');
    append_table(table, {"Name", "Gain"}, {{name, "0.0 dB"}}, {kUnboundedColumn, 8}, 0);
    EXPECT_NE(table.str().find("| " + name + " | 0.0 dB |"), std::string::npos);
    EXPECT_EQ(wrap_text(name, 0), name);
}

} // namespace
} // namespace shatter::mixer::presentation
