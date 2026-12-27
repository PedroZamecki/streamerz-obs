// SPDX-License-Identifier: GPL-2.0-or-later
// Just enough JSON to read a look: obs_data keeps no lists of numbers.
#pragma once
#include <cstdlib>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace face
{
struct Json {
    enum Kind { None, Bool, Number, Text, List, Map } kind = None;
    unsigned line = 1;
    double number = 0;
    std::string text;
    std::vector<Json> list;
    std::map<std::string, Json> map;

    template <typename Read> auto checked(Read read) const -> decltype(read())
    {
        try {
            return read();
        } catch (const std::runtime_error &e) {
            if (std::string(e.what()).rfind("line ", 0) == 0)
                throw;
            throw std::runtime_error("line " + std::to_string(line) + ": " + e.what());
        }
    }

    explicit operator bool() const { return kind != None; }
    const Json &operator[](const char *key) const
    {
        static const Json none;
        auto it = map.find(key);
        return it == map.end() ? none : it->second;
    }
    // A number within bounds, or the default. A wrong kind or a number out of bounds refuses the whole look.
    float num(float def, float low, float high) const
    {
        if (kind == None)
            return def;
        if ((kind != Number && kind != Bool) || !(number >= low && number <= high))
            throw std::runtime_error("a number is out of bounds");
        return float(number);
    }

    static Json parse(const std::string &text)
    {
        const char *p = text.c_str(), *end = p + text.size();
        unsigned line = 1;
        try {
            auto out = value(p, end, 0, line);
            space(p, end, line);
            if (p != end)
                throw std::runtime_error("text after the end");
            return out;
        } catch (const std::runtime_error &e) {
            throw std::runtime_error("line " + std::to_string(line) + ": " + e.what());
        }
    }

  private:
    static void space(const char *&p, const char *end, unsigned &line)
    {
        while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
            line += *p++ == '\n';
    }
    static std::string word(const char *&p, const char *end)
    {
        std::string out;
        for (++p; p < end && *p != '"'; ++p) {
            if (*p == '\\' || static_cast<unsigned char>(*p) < 32)
                throw std::runtime_error("only plain text");
            out += *p;
        }
        if (p == end)
            throw std::runtime_error("text without an end");
        ++p;
        return out;
    }
    static Json value(const char *&p, const char *end, int depth, unsigned &line)
    {
        if (depth > 12)
            throw std::runtime_error("too deep");
        space(p, end, line);
        Json out;
        out.line = line;
        if (p == end)
            throw std::runtime_error("nothing there");
        if (*p == '"') {
            out.kind = Text;
            out.text = word(p, end);
        } else if (*p == '{' || *p == '[') {
            const bool map = *p == '{';
            const char close = map ? '}' : ']';
            out.kind = map ? Map : List;
            ++p;
            space(p, end, line);
            while (p < end && *p != close) {
                if (map) {
                    space(p, end, line);
                    if (p == end || *p != '"')
                        throw std::runtime_error("a name is missing");
                    auto key = word(p, end);
                    space(p, end, line);
                    if (p == end || *p++ != ':')
                        throw std::runtime_error("a colon is missing");
                    out.map[key] = value(p, end, depth + 1, line);
                } else {
                    out.list.push_back(value(p, end, depth + 1, line));
                }
                space(p, end, line);
                if (p < end && *p == ',') {
                    ++p;
                    space(p, end, line);
                    if (p < end && *p == close)
                        throw std::runtime_error("a comma too many");
                } else if (p == end || *p != close) {
                    throw std::runtime_error("a comma is missing");
                }
            }
            if (p == end)
                throw std::runtime_error("no end");
            ++p;
        } else if (!strncmp_(p, end, "true") || !strncmp_(p, end, "false")) {
            out.kind = Bool;
            out.number = *p == 't';
            p += *p == 't' ? 4 : 5;
        } else {
            // Digits by hand: strtod reads a comma for a point in some languages.
            bool minus = *p == '-', some = false;
            p += minus;
            double n = 0, unit = 1;
            for (; p < end && *p >= '0' && *p <= '9'; ++p, some = true)
                n = n * 10 + (*p - '0');
            if (p < end && *p == '.')
                for (++p; p < end && *p >= '0' && *p <= '9'; ++p, some = true)
                    n += (*p - '0') * (unit /= 10);
            if (!some)
                throw std::runtime_error("not a value");
            if (p < end && (*p == 'e' || *p == 'E')) {
                ++p;
                bool negative = p < end && *p == '-';
                if (negative || (p < end && *p == '+'))
                    ++p;
                if (p == end || *p < '0' || *p > '9')
                    throw std::runtime_error("missing exponent");
                unsigned exponent = 0;
                for (; p < end && *p >= '0' && *p <= '9'; ++p) {
                    exponent = exponent * 10 + unsigned(*p - '0');
                    if (exponent > 308)
                        throw std::runtime_error("exponent too large");
                }
                n *= std::pow(10., negative ? -int(exponent) : int(exponent));
            }
            if (!std::isfinite(n))
                throw std::runtime_error("number too large");
            out.kind = Number;
            out.number = minus ? -n : n;
        }
        return out;
    }
    static int strncmp_(const char *p, const char *end, const char *word)
    {
        for (; *word; ++p, ++word)
            if (p == end || *p != *word)
                return 1;
        return 0;
    }
};
} // namespace face
