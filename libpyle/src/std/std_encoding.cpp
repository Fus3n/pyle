#include "pyle/std/std_core_modules.hpp"
#include "pyle/std/std_bytes_util.hpp"
#include "pyle/binder.hpp"
#include "pyle/value.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pyle {

    namespace {

        using Bytes = std::vector<uint8_t>;

        constexpr const char* B64_STD = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        constexpr const char* B64_URL = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

        const std::array<int8_t, 256>& b64_std_table() {
            static const std::array<int8_t, 256> t = [] {
                std::array<int8_t, 256> a{};
                a.fill(-1);
                for (int i = 0; i < 64; ++i) a[static_cast<unsigned char>(B64_STD[i])] = static_cast<int8_t>(i);
                return a;
            }();
            return t;
        }

        const std::array<int8_t, 256>& b64_url_table() {
            static const std::array<int8_t, 256> t = [] {
                std::array<int8_t, 256> a{};
                a.fill(-1);
                for (int i = 0; i < 64; ++i) a[static_cast<unsigned char>(B64_URL[i])] = static_cast<int8_t>(i);
                return a;
            }();
            return t;
        }

        std::string base64_encode_impl(const uint8_t* data, size_t len, const char* alphabet, bool pad) {
            std::string out;
            out.reserve(((len + 2) / 3) * 4);
            size_t i = 0;
            for (; i + 3 <= len; i += 3) {
                const uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                                   (static_cast<uint32_t>(data[i + 1]) << 8) |
                                   static_cast<uint32_t>(data[i + 2]);
                out += alphabet[(n >> 18) & 63];
                out += alphabet[(n >> 12) & 63];
                out += alphabet[(n >> 6) & 63];
                out += alphabet[n & 63];
            }
            const size_t rem = len - i;
            if (rem == 1) {
                const uint32_t n = static_cast<uint32_t>(data[i]) << 16;
                out += alphabet[(n >> 18) & 63];
                out += alphabet[(n >> 12) & 63];
                if (pad) { out += '='; out += '='; }
            } else if (rem == 2) {
                const uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                                   (static_cast<uint32_t>(data[i + 1]) << 8);
                out += alphabet[(n >> 18) & 63];
                out += alphabet[(n >> 12) & 63];
                out += alphabet[(n >> 6) & 63];
                if (pad) out += '=';
            }
            return out;
        }

        bool base64_decode_impl(const std::string& in, const std::array<int8_t, 256>& table, Bytes& out) {
            out.reserve((in.size() / 4) * 3);
            uint32_t buffer = 0;
            int bits = 0;
            size_t pad = 0;
            for (unsigned char c : in) {
                if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
                if (c == '=') { ++pad; continue; }
                const int8_t v = table[c];
                if (v < 0) return false;
                buffer = (buffer << 6) | static_cast<uint32_t>(v);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFF));
                }
            }
            if (pad > 2) return false;
            return true;
        }

        Value encoding_base64_encode(VM& vm, ArgView args) {
            if (args.size() != 1) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64_encode expects 1 argument."); return Value(); }
            Bytes data;
            if (!take_bytes(vm, args[0], data)) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64_encode expects a string or bytes."); return Value(); }
            return to_transient_string(vm, base64_encode_impl(data.data(), data.size(), B64_STD, true));
        }

        Value encoding_base64_decode(VM& vm, ArgView args) {
            if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64_decode expects 1 string argument."); return Value(); }
            const std::string& s = std::get<std::string>(vm.get_heap_object(args[0].as_ref).data);
            Bytes out;
            if (!base64_decode_impl(s, b64_std_table(), out)) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64_decode got invalid input."); return Value(); }
            return bytes_result(vm, std::move(out));
        }

        Value encoding_base64url_encode(VM& vm, ArgView args) {
            if (args.size() != 1) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64url_encode expects 1 argument."); return Value(); }
            Bytes data;
            if (!take_bytes(vm, args[0], data)) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64url_encode expects a string or bytes."); return Value(); }
            return to_transient_string(vm, base64_encode_impl(data.data(), data.size(), B64_URL, false));
        }

        Value encoding_base64url_decode(VM& vm, ArgView args) {
            if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64url_decode expects 1 string argument."); return Value(); }
            const std::string& s = std::get<std::string>(vm.get_heap_object(args[0].as_ref).data);
            Bytes out;
            if (!base64_decode_impl(s, b64_url_table(), out)) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.base64url_decode got invalid input."); return Value(); }
            return bytes_result(vm, std::move(out));
        }

        Value encoding_hex_encode(VM& vm, ArgView args) {
            if (args.size() != 1) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.hex_encode expects 1 argument."); return Value(); }
            Bytes data;
            if (!take_bytes(vm, args[0], data)) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.hex_encode expects a string or bytes."); return Value(); }
            static const char* digits = "0123456789abcdef";
            std::string out;
            out.resize(data.size() * 2);
            for (size_t i = 0; i < data.size(); ++i) {
                out[i * 2] = digits[(data[i] >> 4) & 0xF];
                out[i * 2 + 1] = digits[data[i] & 0xF];
            }
            return to_transient_string(vm, out);
        }

        Value encoding_hex_decode(VM& vm, ArgView args) {
            if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.hex_decode expects 1 string argument."); return Value(); }
            const std::string& s = std::get<std::string>(vm.get_heap_object(args[0].as_ref).data);
            if (s.size() % 2 != 0) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.hex_decode expects an even number of hex digits."); return Value(); }
            Bytes out;
            out.reserve(s.size() / 2);
            for (size_t i = 0; i < s.size(); i += 2) {
                auto digit = [](char c) -> int {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                    return -1;
                };
                const int hi = digit(s[i]);
                const int lo = digit(s[i + 1]);
                if (hi < 0 || lo < 0) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.hex_decode got invalid input."); return Value(); }
                out.push_back(static_cast<uint8_t>((hi << 4) | lo));
            }
            return bytes_result(vm, std::move(out));
        }

        Value encoding_url_encode(VM& vm, ArgView args) {
            if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.url_encode expects 1 string argument."); return Value(); }
            const std::string& raw = std::get<std::string>(vm.get_heap_object(args[0].as_ref).data);
            static const char* digits = "0123456789ABCDEF";
            std::string out;
            out.reserve(raw.size());
            for (char c : raw) {
                const unsigned char uc = static_cast<unsigned char>(c);
                if ((uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9') ||
                    uc == '-' || uc == '_' || uc == '.' || uc == '~') {
                    out += c;
                } else {
                    out += '%';
                    out += digits[(uc >> 4) & 0xF];
                    out += digits[uc & 0xF];
                }
            }
            return to_transient_string(vm, out);
        }

        Value encoding_url_decode(VM& vm, ArgView args) {
            if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) { vm.runtime_error(RuntimeError::ArgumentError, "encoding.url_decode expects 1 string argument."); return Value(); }
            const std::string& raw = std::get<std::string>(vm.get_heap_object(args[0].as_ref).data);
            auto value_of = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            std::string out;
            out.reserve(raw.size());
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '%' && i + 2 < raw.size()) {
                    const int hi = value_of(raw[i + 1]);
                    const int lo = value_of(raw[i + 2]);
                    if (hi >= 0 && lo >= 0) {
                        out += static_cast<char>((hi << 4) | lo);
                        i += 2;
                        continue;
                    }
                }
                if (raw[i] == '+') {
                    out += ' ';
                } else {
                    out += raw[i];
                }
            }
            return to_transient_string(vm, out);
        }
    }

    Value encoding_module_factory(VM& vm) {
        NativeModule m(vm, "encoding");
        m.raw_function("base64_encode", encoding_base64_encode)
         .raw_function("base64_decode", encoding_base64_decode)
         .raw_function("base64url_encode", encoding_base64url_encode)
         .raw_function("base64url_decode", encoding_base64url_decode)
         .raw_function("hex_encode", encoding_hex_encode)
         .raw_function("hex_decode", encoding_hex_decode)
         .raw_function("url_encode", encoding_url_encode)
         .raw_function("url_decode", encoding_url_decode);
        return m.build();
    }
}
