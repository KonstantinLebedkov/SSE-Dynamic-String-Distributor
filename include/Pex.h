#pragma once
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Pex
{
    void install(const std::string& language, const std::vector<std::string>& files);

    struct Rule
    {
        std::string script, state, function;
        unsigned opcode = 255, operand = 255;
        std::string callee, original, string;
        unsigned count = 0;
    };
    using Rules = std::vector<Rule>;
    constexpr size_t limit = 16 * 1024 * 1024;
    struct Result
    {
        std::string bytes;
        size_t matches{};
    };

    // Skyrim PEX 3.2, big endian. Never edit a shared table entry.
    class Reader
    {
        std::string_view data;
        size_t pos{};
        std::vector<std::string_view> table;
        const Rules& rules;
        std::vector<std::vector<size_t>> sites;
        std::string_view object;

        static void require(bool ok)
        {
            if (!ok) throw std::invalid_argument("Invalid or unsupported PEX");
        }
        std::string_view take(size_t length)
        {
            require(length <= data.size() - pos);
            auto v = data.substr(pos, length);
            pos += length;
            return v;
        }
        unsigned num(size_t length)
        {
            unsigned n = 0;
            for (char c : take(length)) n = n * 256 + static_cast<unsigned char>(c);
            return n;
        }
        unsigned byte() { return num(1); }
        unsigned word() { return num(2); }
        std::string_view text() { return take(word()); }
        std::string_view ref()
        {
            auto i = word();
            require(i < table.size());
            return table[i];
        }
        std::string_view value(unsigned type)
        {
            switch (type) {
            case 0: break;
            case 1: case 2: return ref();
            case 3: case 4: take(4); break;
            case 5: take(1); break;
            default: require(false);
            }
            return {};
        }
        void function(std::string_view state, std::string_view name)
        {
            ref(); ref(); take(5);
            for (int group = 0; group < 2; ++group)
                for (auto n = word(); n; --n) { ref(); ref(); }
            std::vector<size_t> relevant;
            for (size_t i = 0; i < rules.size(); ++i) {
                const auto& r = rules[i];
                if (r.script == object && r.state == state && r.function == name)
                    relevant.push_back(i);
            }
            constexpr unsigned arity[]{0,3,3,3,3,3,3,3,3,3,2,2,2,2,2,3,3,3,3,3,1,2,2,3,2,3,1,3,3,3,2,2,3,3,4,4};
            for (auto n = word(); n; --n) {
                auto op = byte();
                require(op < std::size(arity));
                std::string_view callee;
                auto arg = [&](unsigned j) {
                    auto type = byte();
                    auto offset = pos;
                    auto v = value(type);
                    if ((op == 23 && j == 0) || (op == 24 && j == 0) || (op == 25 && j == 1))
                        callee = v;
                    if (type != 2) return;
                    for (auto i : relevant) {
                        const auto& r = rules[i];
                        if (r.opcode == op && r.operand == j && r.original == v && r.callee == callee) {
                            if (sites[i].size() <= r.count) sites[i].push_back(offset);
                        }
                    }
                };
                for (unsigned j = 0; j < arity[op]; ++j) arg(j);
                if (op >= 23 && op <= 25) {
                    require(byte() == 3);
                    auto count = num(4);
                    require(count <= 255);
                    for (unsigned j = 0; j < count; ++j) arg(arity[op] + j);
                }
            }
        }
        void readObject()
        {
            object = ref();
            auto size = num(4);
            require(size >= 4 && size - 4 <= data.size() - pos);
            auto end = pos + size - 4;
            ref(); ref(); take(4); ref();
            for (auto n = word(); n; --n) { ref(); ref(); take(4); value(byte()); }
            for (auto n = word(); n; --n) {
                std::string name(ref());
                ref(); ref(); take(4);
                auto flags = byte();
                if (flags & 4) ref();
                else {
                    if (flags & 1) function({}, name + ".get");
                    if (flags & 2) function({}, name + ".set");
                }
            }
            for (auto n = word(); n; --n) {
                auto state = ref();
                for (auto j = word(); j; --j) function(state, ref());
            }
            require(pos == end);
        }
        static void put(std::string& s, size_t at, size_t v)
        {
            require(v <= 65535);
            s.at(at) = static_cast<char>(v >> 8);
            s.at(at + 1) = static_cast<char>(v & 255);
        }
    public:
        Reader(std::string_view source, const Rules& translations) :
            data(source), rules(translations), sites(rules.size()) {}

        Result run()
        {
            require(data.size() <= limit && num(4) == 0xfa57c0de && word() == 0x0302 && word() == 1);
            take(8); text(); text(); text();
            auto start = pos;
            for (auto n = word(); n; --n) table.push_back(text());
            auto end = pos;
            if (byte()) {
                take(8);
                for (auto n = word(); n; --n) { ref(); ref(); ref(); byte(); take(2 * word()); }
            }
            for (auto n = word(); n; --n) { ref(); byte(); }
            for (auto n = word(); n; --n) readObject();
            require(pos == data.size());
            Result result;
            std::map<std::string_view, size_t> added;
            std::string extra;
            for (size_t i = 0; i < rules.size(); ++i) {
                const auto& r = rules[i];
                if (!r.count || sites[i].size() != r.count || r.string == r.original) continue;
                if (result.bytes.empty()) result.bytes.assign(data);
                auto [it, fresh] = added.emplace(r.string, table.size() + added.size());
                if (fresh) {
                    require(!r.string.empty() && r.string.find('\0') == std::string::npos &&
                        r.string.size() <= 65535 && data.size() + extra.size() + 2 + r.string.size() <= limit);
                    extra.append(2, '\0');
                    put(extra, extra.size() - 2, r.string.size());
                    extra += r.string;
                }
                for (auto at : sites[i]) put(result.bytes, at, it->second);
                result.matches += sites[i].size();
            }
            if (result.matches) {
                put(result.bytes, start, table.size() + added.size());
                result.bytes.insert(end, extra);
            }
            return result;
        }
    };
}
