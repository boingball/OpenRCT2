/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "Json.hpp"

#include "../Diagnostic.h"
#include "FileStream.h"
#include "String.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace OpenRCT2::Json
{
    namespace
    {
        // Reads ordinary JSON, giving the same tree as the library does but several times quicker: loading a park reads
        // hundreds of these files, which took half a minute on a 68060. At anything unusual or wrong (comments, \\u, a
        // character that isn't UTF-8, numbers that don't fit) it gives up, and the library does all of the text.
        class PlainReader
        {
        public:
            PlainReader(const char* begin, const char* end) // *end must be readable, and 0
                : _p(begin)
                , _end(end)
            {
            }

            bool Read(json_t& out)
            {
                if (!Value(out, 0))
                    return false;
                SkipSpace();
                return _p == _end;
            }

        private:
            static constexpr int kMostDepth = 64;
            const char* _p;
            const char* _end;

            void SkipSpace()
            {
                while (*_p == ' ' || *_p == '\n' || *_p == '\r' || *_p == '\t')
                    _p++;
            }

            bool Word(const char* word, size_t length)
            {
                if (static_cast<size_t>(_end - _p) < length || std::memcmp(_p, word, length) != 0)
                    return false;
                _p += length;
                return true;
            }

            static bool Follows(uint8_t c, uint8_t from = 0x80, uint8_t to = 0xBF)
            {
                return c >= from && c <= to;
            }

            // The length of the character of two or more bytes at p; 0 if it is not well formed. (The text ends with a
            // 0, so nothing past the end is read.)
            static size_t Utf8Length(const uint8_t* p)
            {
                const uint8_t c = p[0];
                if (c >= 0xC2 && c <= 0xDF)
                    return Follows(p[1]) ? 2 : 0;
                if (c >= 0xE0 && c <= 0xEF)
                {
                    const uint8_t from = c == 0xE0 ? 0xA0 : 0x80, to = c == 0xED ? 0x9F : 0xBF;
                    return Follows(p[1], from, to) && Follows(p[2]) ? 3 : 0;
                }
                if (c >= 0xF0 && c <= 0xF4)
                {
                    const uint8_t from = c == 0xF0 ? 0x90 : 0x80, to = c == 0xF4 ? 0x8F : 0xBF;
                    return Follows(p[1], from, to) && Follows(p[2]) && Follows(p[3]) ? 4 : 0;
                }
                return 0;
            }

            bool Text(std::string& out)
            {
                const char* start = ++_p; // (past the quote)
                for (;;)
                {
                    const uint8_t c = static_cast<uint8_t>(*_p);
                    if (c == '"')
                    {
                        out.append(start, _p++);
                        return true;
                    }
                    if (c == '\\')
                    {
                        out.append(start, _p++);
                        switch (*_p++)
                        {
                            case '"':
                                out.push_back('"');
                                break;
                            case '\\':
                                out.push_back('\\');
                                break;
                            case '/':
                                out.push_back('/');
                                break;
                            case 'b':
                                out.push_back('\b');
                                break;
                            case 'f':
                                out.push_back('\f');
                                break;
                            case 'n':
                                out.push_back('\n');
                                break;
                            case 'r':
                                out.push_back('\r');
                                break;
                            case 't':
                                out.push_back('\t');
                                break;
                            default:
                                return false;
                        }
                        start = _p;
                    }
                    else if (c < 0x20)
                    {
                        return false; // (the end is one, too)
                    }
                    else if (c < 0x80)
                    {
                        _p++;
                    }
                    else
                    {
                        const size_t length = Utf8Length(reinterpret_cast<const uint8_t*>(_p));
                        if (length == 0)
                            return false;
                        _p += length;
                    }
                }
            }

            static bool IsDigit(char c)
            {
                return c >= '0' && c <= '9';
            }

            bool Number(json_t& out)
            {
                const char* start = _p;
                const bool negative = *_p == '-';
                if (negative)
                    _p++;
                const char* digits = _p;
                if (!IsDigit(*_p))
                    return false;
                uint32_t value = 0;
                while (IsDigit(*_p))
                    value = value * 10 + static_cast<uint32_t>(*_p++ - '0');
                if (*digits == '0' && _p - digits > 1)
                    return false;
                if (*_p != '.' && *_p != 'e' && *_p != 'E')
                {
                    if (_p - digits > 9)
                        return false;
                    if (negative)
                        out = -static_cast<json_t::number_integer_t>(value);
                    else
                        out = static_cast<json_t::number_unsigned_t>(value);
                    return true;
                }
                if (*_p == '.')
                {
                    if (!IsDigit(*++_p))
                        return false;
                    while (IsDigit(*_p))
                        _p++;
                }
                if (*_p == 'e' || *_p == 'E')
                {
                    _p++;
                    if (*_p == '+' || *_p == '-')
                        _p++;
                    if (!IsDigit(*_p))
                        return false;
                    while (IsDigit(*_p))
                        _p++;
                }
                char* stop = nullptr;
                const double number = std::strtod(start, &stop);
                if (stop != _p || !std::isfinite(number))
                    return false;
                out = number;
                return true;
            }

            bool Value(json_t& out, int depth)
            {
                SkipSpace();
                switch (*_p)
                {
                    case '{':
                    {
                        if (depth == kMostDepth)
                            return false;
                        out = json_t::object();
                        auto& members = out.get_ref<json_t::object_t&>();
                        _p++;
                        SkipSpace();
                        if (*_p == '}')
                        {
                            _p++;
                            return true;
                        }
                        for (;;)
                        {
                            SkipSpace();
                            if (*_p != '"')
                                return false;
                            std::string name;
                            if (!Text(name))
                                return false;
                            SkipSpace();
                            if (*_p++ != ':')
                                return false;
                            if (!Value(members[std::move(name)], depth + 1))
                                return false;
                            SkipSpace();
                            const char c = *_p++;
                            if (c == '}')
                                return true;
                            if (c != ',')
                                return false;
                        }
                    }
                    case '[':
                    {
                        if (depth == kMostDepth)
                            return false;
                        out = json_t::array();
                        auto& items = out.get_ref<json_t::array_t&>();
                        _p++;
                        SkipSpace();
                        if (*_p == ']')
                        {
                            _p++;
                            return true;
                        }
                        for (;;)
                        {
                            items.emplace_back();
                            if (!Value(items.back(), depth + 1))
                                return false;
                            SkipSpace();
                            const char c = *_p++;
                            if (c == ']')
                                return true;
                            if (c != ',')
                                return false;
                        }
                    }
                    case '"':
                        out = json_t::string_t();
                        return Text(out.get_ref<json_t::string_t&>());
                    case 't':
                        out = true;
                        return Word("true", 4);
                    case 'f':
                        out = false;
                        return Word("false", 5);
                    case 'n':
                        out = nullptr;
                        return Word("null", 4);
                    default:
                        return Number(out);
                }
            }
        };
    } // namespace

    json_t ReadFromFile(u8string_view path, size_t maxSize)
    {
        auto fs = FileStream(path, FileMode::open);

        size_t fileLength = static_cast<size_t>(fs.GetLength());
        if (fileLength > maxSize)
        {
            throw IOException("Json file too large.");
        }

        auto fileData = std::string(static_cast<size_t>(fileLength) + 1, '\0');
        fs.Read(static_cast<void*>(fileData.data()), fileLength);

        json_t json;
        if (PlainReader(fileData.data(), fileData.data() + fileLength).Read(json))
        {
            return json;
        }
        json = nullptr;

        try
        {
            json = json_t::parse(fileData, /* callback */ nullptr, /* allow_exceptions */ true, /* ignore_comments */ true);
        }
        catch (const json_t::exception& e)
        {
            throw JsonException(
                String::stdFormat(
                    "Unable to parse JSON file (%.*s)\n\t%s", static_cast<int>(path.length()), path.data(), e.what()));
        }

        return json;
    }

    void WriteToFile(u8string_view path, const json_t& jsonData, int indentSize)
    {
        // Serialise JSON
        std::string jsonOutput = jsonData.dump(indentSize);

        // Write to file
        auto fs = FileStream(path, FileMode::write);
        fs.Write(jsonOutput.data(), jsonOutput.size());
    }

    json_t FromString(std::string_view raw)
    {
        json_t json;

        try
        {
            json = json_t::parse(raw, /* callback */ nullptr, /* allow_exceptions */ true, /* ignore_comments */ true);
        }
        catch (const json_t::exception& e)
        {
            LOG_ERROR("Unable to parse JSON string (%.*s)\n\t%s", static_cast<int>(raw.length()), raw.data(), e.what());
        }

        return json;
    }

    json_t FromVector(const std::vector<uint8_t>& vec)
    {
        json_t json;

        try
        {
            json = json_t::parse(
                vec.begin(), vec.end(), /* callback */ nullptr, /* allow_exceptions */ true, /* ignore_comments */ true);
        }
        catch (const json_t::exception& e)
        {
            LOG_ERROR("Unable to parse JSON vector (%.*s)\n\t%s", static_cast<int>(vec.size()), vec.data(), e.what());
        }

        return json;
    }

    std::string GetString(const json_t& jsonObj, const std::string& defaultValue)
    {
        return jsonObj.is_string() ? jsonObj.get<std::string>() : defaultValue;
    }

    bool GetBoolean(const json_t& jsonObj, bool defaultValue)
    {
        return jsonObj.is_boolean() ? jsonObj.get<bool>() : defaultValue;
    }

    json_t AsObject(const json_t& jsonObj)
    {
        return jsonObj.is_object() ? jsonObj : json_t::object();
    }

    json_t AsArray(const json_t& jsonObj)
    {
        if (jsonObj.is_array())
        {
            return jsonObj;
        }

        json_t retVal = json_t::array();

        if (jsonObj.is_object())
        {
            for (const auto& jItem : jsonObj)
            {
                retVal.push_back(jItem);
            }
        }
        else if (!jsonObj.is_null())
        {
            retVal.push_back(jsonObj);
        }

        return retVal;
    }
} // namespace OpenRCT2::Json
