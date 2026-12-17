#pragma once
// Exports a report Document as PDF (A4, built-in Helvetica fonts) or as the XML parts of a Word .docx
// (the plugin zips the parts). Plain C++, no dependencies.

#include "Report.h"
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace refdeck
{

// ---------- text helpers ----------
namespace docexport
{
    // UTF-8 -> WinAnsi (cp1252) for the PDF's standard fonts; unknown characters become '?'
    inline std::string toWinAnsi (const std::string& s)
    {
        std::string out;
        for (size_t i = 0; i < s.size();)
        {
            const unsigned char c = (unsigned char) s[i];
            unsigned cp = c; int len = 1;
            if (c >= 0xF0 && i + 3 < s.size() + 0) { cp = ((c & 7u) << 18) | ((s[i+1] & 63u) << 12) | ((s[i+2] & 63u) << 6) | (s[i+3] & 63u); len = 4; }
            else if (c >= 0xE0 && i + 2 < s.size()) { cp = ((c & 15u) << 12) | ((s[i+1] & 63u) << 6) | (s[i+2] & 63u); len = 3; }
            else if (c >= 0xC0 && i + 1 < s.size()) { cp = ((c & 31u) << 6) | (s[i+1] & 63u); len = 2; }
            i += (size_t) len;
            if (cp < 128) { out += (char) cp; continue; }
            switch (cp)
            {
                case 0x2022: out += '\x95'; break;          // bullet
                case 0x2013: out += '\x96'; break;          // en dash
                case 0x2014: out += '\x97'; break;          // em dash
                case 0x2018: out += '\x91'; break; case 0x2019: out += '\x92'; break;
                case 0x201C: out += '\x93'; break; case 0x201D: out += '\x94'; break;
                case 0x00B1: out += '\xB1'; break; case 0x00B7: out += '\xB7'; break;
                case 0x00B0: out += '\xB0'; break; case 0x00D7: out += '\xD7'; break;
                case 0x2212: out += '-'; break;             // minus sign
                case 0x2264: out += "<="; break; case 0x2265: out += ">="; break; case 0x2248: out += '~'; break;
                default: out += cp >= 0xA0 && cp <= 0xFF ? (char) cp : '?';
            }
        }
        return out;
    }

    // Adobe font metrics (1/1000 em) for WinAnsi 32..126, plus a few extras
    inline int charWidth (unsigned char c, bool bold)
    {
        static const short reg[95] = { 278,278,355,556,556,889,667,191,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,278,278,584,584,584,556,
            1015,667,667,722,722,667,611,778,722,278,500,667,556,833,722,778,667,778,722,667,611,722,667,944,667,667,611,278,278,278,469,556,
            333,556,556,500,556,556,278,556,556,222,222,500,222,833,556,556,556,556,333,500,278,556,500,722,500,500,500,334,260,334,584 };
        static const short bld[95] = { 278,333,474,556,556,889,722,238,333,333,389,584,278,333,278,278,556,556,556,556,556,556,556,556,556,556,333,333,584,584,584,611,
            975,722,722,722,722,667,611,778,722,278,556,722,611,833,722,778,667,778,722,667,611,722,667,944,667,667,611,333,278,333,584,556,
            333,556,611,556,611,556,333,611,611,278,278,556,278,889,611,611,611,611,389,556,333,611,556,778,556,556,500,389,280,389,584 };
        if (c >= 32 && c <= 126) return (bold ? bld : reg)[c - 32];
        switch (c)
        {
            case 0x95: return 350; case 0x96: return 556; case 0x97: return 1000;
            case 0x91: case 0x92: return bold ? 278 : 222; case 0x93: case 0x94: return bold ? 500 : 333;
            case 0xB1: return 584; case 0xB7: return 278; case 0xB0: return 400; case 0xD7: return 584;
            default: return 556;
        }
    }
    inline double textWidth (const std::string& winAnsi, bool bold, double size)
    {
        double w = 0; for (unsigned char c : winAnsi) w += charWidth (c, bold);
        return w * size / 1000.0;
    }
    inline std::vector<std::string> wrap (const std::string& winAnsi, bool bold, double size, double maxW)
    {
        std::vector<std::string> lines;
        std::string line, word;
        auto flushWord = [&]
        {
            if (word.empty()) return;
            const std::string cand = line.empty() ? word : line + " " + word;
            if (textWidth (cand, bold, size) <= maxW || line.empty())
            {
                // a single word wider than the column gets broken by characters
                if (line.empty() && textWidth (word, bold, size) > maxW)
                {
                    std::string part;
                    for (char ch : word)
                    {
                        if (textWidth (part + ch, bold, size) > maxW && ! part.empty()) { lines.push_back (part); part.clear(); }
                        part += ch;
                    }
                    line = part;
                }
                else line = cand;
            }
            else { lines.push_back (line); line = word; }
            word.clear();
        };
        for (char ch : winAnsi)
        {
            if (ch == '\n') { flushWord(); lines.push_back (line); line.clear(); }
            else if (ch == ' ') flushWord();
            else word += ch;
        }
        flushWord();
        if (! line.empty() || lines.empty()) lines.push_back (line);
        return lines;
    }
    inline std::string pdfEscape (const std::string& s)
    {
        std::string o;
        for (char c : s) { if (c == '(' || c == ')' || c == '\\') o += '\\'; o += c; }
        return o;
    }
    inline std::string num (double v) { char b[32]; std::snprintf (b, sizeof b, "%.2f", v); return b; }

    inline std::string xmlEscape (const std::string& s)
    {
        std::string o;
        for (char c : s)
            switch (c) { case '&': o += "&amp;"; break; case '<': o += "&lt;"; break; case '>': o += "&gt;"; break; case '"': o += "&quot;"; break; default: o += c; }
        return o;
    }
}

// ---------------------------------------------------------------------------------------------------------
// PDF
inline std::string documentToPdf (const Document& doc)
{
    using namespace docexport;
    const double pageW = 595.28, pageH = 841.89, margin = 46.0, contentW = pageW - 2 * margin;
    const double bottom = margin + 18.0;   // room for the footer
    std::vector<std::string> pages;
    std::string cur;
    double y = pageH - margin;

    auto newPage = [&] { pages.push_back (cur); cur.clear(); y = pageH - margin; };
    auto ensure = [&] (double h) { if (y - h < bottom) newPage(); };
    auto text = [&] (double x, double yy, const std::string& s, bool bold, double size, double grey = 0.0)
    {
        cur += num (grey) + " g BT /" + std::string (bold ? "F2 " : "F1 ") + num (size) + " Tf " + num (x) + " " + num (yy) + " Td (" + pdfEscape (s) + ") Tj ET\n";
    };
    auto rect = [&] (double x, double yy, double w, double h, double fillGrey, bool stroke, double r = -1, double gC = -1, double bC = -1)
    {
        if (r >= 0) cur += num (r) + " " + num (gC) + " " + num (bC) + " rg ";
        else cur += num (fillGrey) + " g ";
        cur += num (x) + " " + num (yy) + " " + num (w) + " " + num (h) + " re " + (stroke ? "B\n" : "f\n");
    };

    for (const auto& b : doc.blocks)
    {
        switch (b.type)
        {
            case DocBlock::Title:
            {
                ensure (40); y -= 22; text (margin, y, toWinAnsi (b.text), true, 20); y -= 10; break;
            }
            case DocBlock::Heading: case DocBlock::SubHeading:
            {
                const bool h1 = b.type == DocBlock::Heading;
                const double size = h1 ? 14 : 11.5;
                ensure (size + 40);   // keep a heading with what follows
                y -= h1 ? 18 : 12;
                text (margin, y - size, toWinAnsi (b.text), true, size, h1 ? 0.1 : 0.2);
                y -= size + 6;
                if (h1) { cur += "0.75 G 0.6 w " + num (margin) + " " + num (y + 2) + " m " + num (margin + contentW) + " " + num (y + 2) + " l S\n"; y -= 4; }
                break;
            }
            case DocBlock::Paragraph: case DocBlock::Small: case DocBlock::Bullet:
            {
                const double size = b.type == DocBlock::Small ? 8.5 : 9.5, lead = size * 1.35;
                const double indent = b.type == DocBlock::Bullet ? 14 : 0;
                const auto lines = wrap (toWinAnsi (b.text), false, size, contentW - indent);
                y -= 3;
                for (size_t i = 0; i < lines.size(); ++i)
                {
                    ensure (lead);
                    y -= lead;
                    if (i == 0 && b.type == DocBlock::Bullet) text (margin + 3, y, "\x95", false, size);
                    text (margin + indent, y, lines[i], false, size, b.type == DocBlock::Small ? 0.35 : 0.0);
                }
                y -= b.type == DocBlock::Bullet ? 1 : 4;
                break;
            }
            case DocBlock::Table:
            {
                const size_t nc = b.header.size();
                if (nc == 0) break;
                double total = 0; for (size_t c = 0; c < nc; ++c) total += c < b.colWeights.size() ? b.colWeights[c] : 1.0f;
                std::vector<double> w (nc);
                for (size_t c = 0; c < nc; ++c) w[c] = contentW * (c < b.colWeights.size() ? b.colWeights[c] : 1.0f) / total;
                const double size = nc >= 7 ? 7.2 : nc >= 5 ? 7.8 : 8.3, lead = size * 1.25, pad = 3.0;
                auto rowLines = [&] (const std::vector<std::string>& cells, bool bold)
                {
                    std::vector<std::vector<std::string>> out (nc);
                    for (size_t c = 0; c < nc; ++c) out[c] = wrap (toWinAnsi (c < cells.size() ? cells[c] : ""), bold, size, w[c] - 2 * pad);
                    return out;
                };
                auto rowHeight = [&] (const std::vector<std::vector<std::string>>& L)
                { size_t m = 1; for (auto& l : L) m = std::max (m, l.size()); return (double) m * lead + 2 * pad; };
                auto drawRow = [&] (const std::vector<std::vector<std::string>>& L, double h, bool bold, int style)
                {
                    double x = margin;
                    for (size_t c = 0; c < nc; ++c)
                    {
                        if (style == -1) rect (x, y - h, w[c], h, 0.88, true);
                        else if (style == 3) rect (x, y - h, w[c], h, 0, true, 1.0, 0.93, 0.86);
                        else if (style == 2) rect (x, y - h, w[c], h, 0.96, true);
                        else rect (x, y - h, w[c], h, 1.0, true);
                        double ty = y - pad - size;
                        for (auto& line : L[c]) { text (x + pad, ty + 1.5, line, bold, size); ty -= lead; }
                        x += w[c];
                    }
                    y -= h;
                };
                cur += "0.7 G 0.4 w\n";
                const auto head = rowLines (b.header, true);
                const double hh = rowHeight (head);
                y -= 4;
                ensure (hh + 3 * lead);
                drawRow (head, hh, true, -1);
                for (size_t r = 0; r < b.rows.size(); ++r)
                {
                    const int style = r < b.rowStyle.size() ? b.rowStyle[r] : 0;
                    const bool bold = style == 1;
                    const auto L = rowLines (b.rows[r], bold);
                    const double h = rowHeight (L);
                    if (y - h < bottom) { newPage(); cur += "0.7 G 0.4 w\n"; drawRow (head, hh, true, -1); }
                    drawRow (L, h, bold, style);
                }
                y -= 8;
                break;
            }
        }
    }
    pages.push_back (cur);

    // footers
    for (size_t i = 0; i < pages.size(); ++i)
    {
        std::string f = "0.45 g BT /F1 7.5 Tf " + num (margin) + " " + num (margin - 6) + " Td (" + pdfEscape (toWinAnsi (doc.title)) + ") Tj ET\n";
        const std::string pn = "Page " + std::to_string (i + 1) + " of " + std::to_string (pages.size());
        f += "0.45 g BT /F1 7.5 Tf " + num (pageW - margin - textWidth (pn, false, 7.5)) + " " + num (margin - 6) + " Td (" + pn + ") Tj ET\n";
        pages[i] += f;
    }

    // assemble: 1 catalog, 2 pages, 3 F1, 4 F2, then page/content pairs
    std::vector<std::string> objs;
    objs.push_back ("<< /Type /Catalog /Pages 2 0 R >>");
    std::string kids;
    for (size_t i = 0; i < pages.size(); ++i) kids += std::to_string (5 + 2 * i) + " 0 R ";
    objs.push_back ("<< /Type /Pages /Kids [ " + kids + "] /Count " + std::to_string (pages.size()) + " >>");
    objs.push_back ("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    objs.push_back ("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");
    for (size_t i = 0; i < pages.size(); ++i)
    {
        objs.push_back ("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num (pageW) + " " + num (pageH) + "] /Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> /Contents "
                        + std::to_string (6 + 2 * i) + " 0 R >>");
        objs.push_back ("<< /Length " + std::to_string (pages[i].size()) + " >>\nstream\n" + pages[i] + "endstream");
    }
    std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> offs;
    for (size_t i = 0; i < objs.size(); ++i)
    {
        offs.push_back (out.size());
        out += std::to_string (i + 1) + " 0 obj\n" + objs[i] + "\nendobj\n";
    }
    const size_t xref = out.size();
    out += "xref\n0 " + std::to_string (objs.size() + 1) + "\n0000000000 65535 f \n";
    for (auto o : offs) { char b[24]; std::snprintf (b, sizeof b, "%010zu 00000 n \n", o); out += b; }
    out += "trailer\n<< /Size " + std::to_string (objs.size() + 1) + " /Root 1 0 R /Info << /Title (" + pdfEscape (toWinAnsi (doc.title)) + ") /Producer (RefDeck) >> >>\nstartxref\n"
           + std::to_string (xref) + "\n%%EOF\n";
    return out;
}

// ---------------------------------------------------------------------------------------------------------
// Word (.docx): returns path -> content for each part of the package
inline std::vector<std::pair<std::string, std::string>> documentToDocxParts (const Document& doc)
{
    using namespace docexport;
    const int textTwips = 11906 - 2 * 1000;   // A4 width minus 1000-twip margins
    std::string body;
    auto run = [] (const std::string& t, bool bold = false, int halfPts = 0, const char* colour = nullptr)
    {
        std::string rpr;
        if (bold) rpr += "<w:b/>";
        if (colour) rpr += std::string ("<w:color w:val=\"") + colour + "\"/>";
        if (halfPts) rpr += "<w:sz w:val=\"" + std::to_string (halfPts) + "\"/><w:szCs w:val=\"" + std::to_string (halfPts) + "\"/>";
        return "<w:r>" + (rpr.empty() ? std::string() : "<w:rPr>" + rpr + "</w:rPr>") + "<w:t xml:space=\"preserve\">" + xmlEscape (t) + "</w:t></w:r>";
    };
    for (const auto& b : doc.blocks)
    {
        switch (b.type)
        {
            case DocBlock::Title:      body += "<w:p><w:pPr><w:pStyle w:val=\"Title\"/></w:pPr>" + run (b.text) + "</w:p>"; break;
            case DocBlock::Heading:    body += "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr>" + run (b.text) + "</w:p>"; break;
            case DocBlock::SubHeading: body += "<w:p><w:pPr><w:pStyle w:val=\"Heading2\"/></w:pPr>" + run (b.text) + "</w:p>"; break;
            case DocBlock::Paragraph:  body += "<w:p>" + run (b.text) + "</w:p>"; break;
            case DocBlock::Small:      body += "<w:p>" + run (b.text, false, 17, "595959") + "</w:p>"; break;
            case DocBlock::Bullet:
                body += "<w:p><w:pPr><w:spacing w:after=\"40\"/><w:ind w:left=\"360\" w:hanging=\"240\"/></w:pPr>" + run (u8"\u2022\t") + run (b.text) + "</w:p>"; break;
            case DocBlock::Table:
            {
                const size_t nc = b.header.size();
                double total = 0; for (size_t c = 0; c < nc; ++c) total += c < b.colWeights.size() ? b.colWeights[c] : 1.0f;
                std::vector<int> w (nc);
                for (size_t c = 0; c < nc; ++c) w[c] = (int) (textTwips * (c < b.colWeights.size() ? b.colWeights[c] : 1.0f) / total);
                const int halfPts = nc >= 7 ? 14 : nc >= 5 ? 15 : 16;
                std::string t = "<w:tbl><w:tblPr><w:tblW w:w=\"5000\" w:type=\"pct\"/><w:tblLayout w:type=\"fixed\"/><w:tblBorders>";
                for (const char* side : { "top", "left", "bottom", "right", "insideH", "insideV" })
                    t += std::string ("<w:") + side + " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"BFBFBF\"/>";
                t += "</w:tblBorders><w:tblCellMar><w:top w:w=\"30\" w:type=\"dxa\"/><w:left w:w=\"70\" w:type=\"dxa\"/><w:bottom w:w=\"30\" w:type=\"dxa\"/><w:right w:w=\"70\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>";
                for (int cw : w) t += "<w:gridCol w:w=\"" + std::to_string (cw) + "\"/>";
                t += "</w:tblGrid>";
                auto row = [&] (const std::vector<std::string>& cells, bool header, int style)
                {
                    std::string r = "<w:tr>" + std::string (header ? "<w:trPr><w:tblHeader/><w:cantSplit/></w:trPr>" : "<w:trPr><w:cantSplit/></w:trPr>");
                    const char* fill = header ? "E0E0E0" : style == 3 ? "FFEEDB" : style == 2 ? "F4F4F4" : nullptr;
                    for (size_t c = 0; c < nc; ++c)
                    {
                        r += "<w:tc><w:tcPr><w:tcW w:w=\"" + std::to_string (w[c]) + "\" w:type=\"dxa\"/>";
                        if (fill) r += std::string ("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"") + fill + "\"/>";
                        r += "</w:tcPr><w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\"/></w:pPr>" + run (c < cells.size() ? cells[c] : "", header || style == 1, halfPts) + "</w:p></w:tc>";
                    }
                    return r + "</w:tr>";
                };
                t += row (b.header, true, 0);
                for (size_t r = 0; r < b.rows.size(); ++r) t += row (b.rows[r], false, r < b.rowStyle.size() ? b.rowStyle[r] : 0);
                t += "</w:tbl><w:p><w:pPr><w:spacing w:after=\"60\"/></w:pPr></w:p>";
                body += t;
                break;
            }
        }
    }
    const std::string ns = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"";
    const std::string document = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:document " + ns + "><w:body>" + body
        + "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1000\" w:right=\"1000\" w:bottom=\"1000\" w:left=\"1000\" w:header=\"500\" w:footer=\"500\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>";

    const std::string styles = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" w:eastAsia=\"Calibri\" w:cs=\"Calibri\"/><w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/><w:lang w:val=\"en-US\"/></w:rPr></w:rPrDefault>"
        "<w:pPrDefault><w:pPr><w:spacing w:after=\"100\" w:line=\"264\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>"
        "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"Title\"><w:name w:val=\"Title\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/><w:pPr><w:spacing w:after=\"80\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"40\"/><w:szCs w:val=\"40\"/></w:rPr></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/><w:pPr><w:keepNext/><w:spacing w:before=\"300\" w:after=\"100\"/><w:pBdr><w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"1\" w:color=\"BFBFBF\"/></w:pBdr><w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:b/><w:color w:val=\"1F1F1F\"/><w:sz w:val=\"28\"/><w:szCs w:val=\"28\"/></w:rPr></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:qFormat/><w:pPr><w:keepNext/><w:spacing w:before=\"200\" w:after=\"60\"/><w:outlineLvl w:val=\"1\"/></w:pPr><w:rPr><w:b/><w:color w:val=\"333333\"/><w:sz w:val=\"23\"/><w:szCs w:val=\"23\"/></w:rPr></w:style>"
        "</w:styles>";

    const std::string types = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
        "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
        "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>";
    const std::string rels = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>";
    const std::string docRels = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>";
    const std::string core = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>" + xmlEscape (doc.title) + "</dc:title><dc:creator>RefDeck</dc:creator></cp:coreProperties>";
    return { { "[Content_Types].xml", types }, { "_rels/.rels", rels }, { "docProps/core.xml", core },
             { "word/document.xml", document }, { "word/styles.xml", styles }, { "word/_rels/document.xml.rels", docRels } };
}

} // namespace refdeck
