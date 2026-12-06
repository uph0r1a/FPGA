// A very small JSON helper (no library needed): writing strings safely, and reading simple JSON.
// virtual_board.cpp uses json_escape() to write its answers; test_e2e.cpp uses Json::parse() to read them.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace jl
{

    // Text -> a quoted JSON string ("..." with the special characters escaped).
    inline std::string json_escape(const std::string &text)
    {
        std::string out = "\"";
        for (unsigned char c : text)
        {
            if (c == '"')
                out += "\\\"";
            else if (c == '\\')
                out += "\\\\";
            else if (c == '\n')
                out += "\\n";
            else if (c == '\r')
                out += "\\r";
            else if (c == '\t')
                out += "\\t";
            else if (c < 0x20)
            {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            }
            else
                out += static_cast<char>(c);
        }
        return out + "\"";
    }

    // A parsed JSON value: null, true/false, a number, a string, a list or an object.
    struct Json
    {
        enum class Type
        {
            Null,
            Bool,
            Number,
            String,
            List,
            Object
        };
        Type type = Type::Null;
        bool boolean = false;
        double number = 0;
        std::string text;
        std::vector<Json> items;            // when type is List
        std::map<std::string, Json> fields; // when type is Object

        bool has(const std::string &key) const { return fields.count(key) > 0; }
        const Json &operator[](const std::string &key) const
        {
            auto found = fields.find(key);
            if (found == fields.end())
                throw std::runtime_error("JSON: missing field " + key);
            return found->second;
        }
        long long as_int() const { return static_cast<long long>(number); }
        bool as_bool() const { return type == Type::Bool ? boolean : number != 0; }

        static Json parse(const std::string &source)
        {
            std::size_t position = 0;
            Json value = parse_value(source, position);
            skip_spaces(source, position);
            if (position != source.size())
                throw std::runtime_error("JSON: extra text after the value");
            return value;
        }

    private:
        static void skip_spaces(const std::string &s, std::size_t &i)
        {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t'))
                i++;
        }

        static std::string parse_string(const std::string &s, std::size_t &i)
        {
            std::string out;
            i++; // the opening quote
            while (i < s.size() && s[i] != '"')
            {
                if (s[i] == '\\' && i + 1 < s.size())
                {
                    i++;
                    char c = s[i];
                    if (c == 'n')
                        out += '\n';
                    else if (c == 'r')
                        out += '\r';
                    else if (c == 't')
                        out += '\t';
                    else if (c == 'u' && i + 4 < s.size())
                    {
                        out += static_cast<char>(std::strtol(s.substr(i + 1, 4).c_str(), nullptr, 16));
                        i += 4;
                    }
                    else
                        out += c;
                }
                else
                {
                    out += s[i];
                }
                i++;
            }
            if (i >= s.size())
                throw std::runtime_error("JSON: string is not closed");
            i++; // the closing quote
            return out;
        }

        static Json parse_value(const std::string &s, std::size_t &i)
        {
            skip_spaces(s, i);
            if (i >= s.size())
                throw std::runtime_error("JSON: unexpected end");
            Json v;
            char c = s[i];
            if (c == '{')
            {
                v.type = Type::Object;
                i++;
                skip_spaces(s, i);
                if (s[i] == '}')
                {
                    i++;
                    return v;
                }
                for (;;)
                {
                    skip_spaces(s, i);
                    std::string key = parse_string(s, i);
                    skip_spaces(s, i);
                    if (s[i] != ':')
                        throw std::runtime_error("JSON: expected ':'");
                    i++;
                    v.fields[key] = parse_value(s, i);
                    skip_spaces(s, i);
                    if (s[i] == ',')
                    {
                        i++;
                        continue;
                    }
                    if (s[i] == '}')
                    {
                        i++;
                        return v;
                    }
                    throw std::runtime_error("JSON: expected ',' or '}'");
                }
            }
            if (c == '[')
            {
                v.type = Type::List;
                i++;
                skip_spaces(s, i);
                if (s[i] == ']')
                {
                    i++;
                    return v;
                }
                for (;;)
                {
                    v.items.push_back(parse_value(s, i));
                    skip_spaces(s, i);
                    if (s[i] == ',')
                    {
                        i++;
                        continue;
                    }
                    if (s[i] == ']')
                    {
                        i++;
                        return v;
                    }
                    throw std::runtime_error("JSON: expected ',' or ']'");
                }
            }
            if (c == '"')
            {
                v.type = Type::String;
                v.text = parse_string(s, i);
                return v;
            }
            if (s.compare(i, 4, "true") == 0)
            {
                v.type = Type::Bool;
                v.boolean = true;
                i += 4;
                return v;
            }
            if (s.compare(i, 5, "false") == 0)
            {
                v.type = Type::Bool;
                v.boolean = false;
                i += 5;
                return v;
            }
            if (s.compare(i, 4, "null") == 0)
            {
                i += 4;
                return v;
            }
            char *end = nullptr;
            v.number = std::strtod(s.c_str() + i, &end);
            if (end == s.c_str() + i)
                throw std::runtime_error("JSON: unexpected character");
            v.type = Type::Number;
            i = static_cast<std::size_t>(end - s.c_str());
            return v;
        }
    };

} // namespace jl
