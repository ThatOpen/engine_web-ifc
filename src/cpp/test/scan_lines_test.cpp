/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "../web-ifc/parsing/IfcTokenStream.h"

#include "TinyCppTest.hpp"

namespace {

struct ScannedLine
{
    uint32_t expressID;
    std::string label;
    std::string text;
    std::vector<uint32_t> references = {};
    bool operator==(const ScannedLine &) const = default;
};

webifc::parsing::LineScan Scan(const std::string &content, size_t chunkSize, std::vector<ScannedLine> &lines)
{
    return webifc::parsing::IfcTokenStream::ScanLines(content, chunkSize,
        [&](uint32_t expressID, std::string_view label, size_t offset, size_t length, const std::vector<uint32_t> &references)
        {
            lines.push_back({expressID, std::string(label), content.substr(offset, length), references});
        });
}

const std::string source = "DATA;\n/* ; */ #1 = IFCWALL('a;''b',\n #2,(#3,IFCX(#2),'#4'));#2=IFCSLAB(\"0F\",.T.) ;\nENDSEC;";
const std::vector<ScannedLine> sourceLines = {
    {0, "DATA", "DATA;"},
    {1, "IFCWALL", "#1 = IFCWALL('a;''b',\n #2,(#3,IFCX(#2),'#4'));", {2, 3, 2}},
    {2, "IFCSLAB", "#2=IFCSLAB(\"0F\",.T.) ;"},
    {0, "ENDSEC", "ENDSEC;"}};

} // namespace

// The ranges are those of the lines in the source, whatever the size of the chunks it is read in
TEST(ScanLinesReportsSourceRanges)
{
    for (size_t chunkSize : {1, 2, 3, 7, 16, 1024})
    {
        std::vector<ScannedLine> lines;
        const auto scan = Scan(source, chunkSize, lines);
        ASSERT(!scan.malformed && !scan.unterminated);
        ASSERT(scan.consumed == source.size());
        ASSERT(lines == sourceLines);
    }
}

// A source gives the same lines wherever it is cut in two
TEST(ScanLinesContinuesWhereAPartEnds)
{
    for (size_t cut = 0; cut <= source.size(); cut++)
    {
        std::vector<ScannedLine> lines;
        const auto first = Scan(source.substr(0, cut), 16, lines);
        ASSERT(!first.malformed);
        ASSERT(first.consumed <= cut);
        const auto second = Scan(source.substr(first.consumed), 16, lines);
        ASSERT(!second.malformed && !second.unterminated);
        ASSERT(lines == sourceLines);
    }
}

TEST(ScanLinesTellsUnterminatedFromMalformed)
{
    for (const char *end : {"#2=IFCSLAB('unfinished", "/* unfinished", "#2=IFCSLAB(.UNFINISHED", "#2=IFCSLAB(\"0F"})
    {
        std::vector<ScannedLine> lines;
        const auto scan = Scan(std::string("#1=IFCWALL($);") + end, 16, lines);
        ASSERT(scan.unterminated && !scan.malformed);
        ASSERT(scan.consumed == 14);
    }
    std::vector<ScannedLine> lines;
    ASSERT(Scan("#1=IFCSLAB(\"0G\");#2=IFCWALL($);", 16, lines).malformed);
}

// "#5;" gives its ID to the next line that has a type
TEST(ScanLinesLeavesOutWhatPrecedesTheType)
{
    std::vector<ScannedLine> lines;
    Scan("#5;#6=IFCWALL(#7);", 16, lines);
    ASSERT(lines.size() == 1 && lines[0].expressID == 5 && lines[0].references == std::vector<uint32_t>{7});
}

TEST(ScanLinesReportsAnIdOver32Bits)
{
    std::vector<ScannedLine> lines;
    ASSERT(!Scan("#4294967295=IFCWALL(#4294967295);", 16, lines).malformed);
    ASSERT(lines.size() == 1 && lines[0].expressID == 4294967295);
    for (const char *source : {"#4294967296=IFCWALL($);", "#1=IFCWALL(#10000000000);", "#4294967296"})
    {
        const auto scan = Scan(source, 16, lines);
        ASSERT(scan.malformed && scan.idTooLarge && !scan.unterminated);
    }
}
