// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ultimate/device_info.h>

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace flipsid::ultimate {

namespace {

struct DocFree {
    void operator()(yyjson_doc* doc) const noexcept { yyjson_doc_free(doc); }
};
using Doc = std::unique_ptr<yyjson_doc, DocFree>;

Doc parseJson(std::string_view text, std::string& error)
{
    yyjson_read_err err{};
    // Without YYJSON_READ_INSITU yyjson only reads the text, so the cast is safe.
    Doc doc(yyjson_read_opts(const_cast<char*>(text.data()), text.size(), 0, nullptr, &err));
    if (!doc) {
        error = std::string("not JSON: ") + (err.msg != nullptr ? err.msg : "unknown error");
    }
    return doc;
}

std::string stringMember(yyjson_val* object, const char* key)
{
    yyjson_val* value = yyjson_obj_get(object, key);
    return yyjson_is_str(value) ? std::string(yyjson_get_str(value), yyjson_get_len(value))
                                : std::string();
}

yyjson_val* member(yyjson_val* object, std::string_view key)
{
    return yyjson_obj_getn(object, key.data(), key.size());
}

// "3.15a" → numbers {3, 15}, suffix "a". Anything after the first letter counts as suffix.
struct Version {
    std::vector<unsigned long> numbers;
    std::string suffix;
};

Version splitVersion(std::string_view text)
{
    Version v;
    std::size_t i = 0;
    while (i < text.size() && text[i] == ' ') {
        ++i;
    }
    while (i < text.size()) {
        if (text[i] >= '0' && text[i] <= '9') {
            unsigned long n = 0;
            while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
                n = n * 10 + static_cast<unsigned long>(text[i] - '0');
                ++i;
            }
            v.numbers.push_back(n);
        } else if (text[i] == '.') {
            ++i;
        } else {
            break;
        }
    }
    for (; i < text.size(); ++i) {
        const char c = text[i];
        v.suffix += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    while (!v.suffix.empty() && v.suffix.back() == ' ') {
        v.suffix.pop_back();
    }
    return v;
}

} // namespace

const char* describe(DeviceClass deviceClass)
{
    switch (deviceClass) {
    case DeviceClass::Unknown:
        return "Unknown";
    case DeviceClass::Cartridge:
        return "Cartridge";
    case DeviceClass::Machine:
        return "Machine";
    }
    return "?";
}

std::optional<DeviceInfo> parseInfo(std::string_view json, std::string& error)
{
    const Doc doc = parseJson(json, error);
    if (!doc) {
        return std::nullopt;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        error = "not a JSON object";
        return std::nullopt;
    }
    if (!yyjson_is_str(yyjson_obj_get(root, "firmware_version"))) {
        error = "no firmware_version";
        return std::nullopt;
    }
    DeviceInfo info;
    info.product = stringMember(root, "product");
    info.firmware = stringMember(root, "firmware_version");
    info.core = stringMember(root, "core_version");
    info.fpga = stringMember(root, "fpga_version");
    info.gitHash = stringMember(root, "git_commit_hash");
    info.hostname = stringMember(root, "hostname");
    info.deviceClass = classify(info.product, yyjson_obj_get(root, "core_version") != nullptr);
    return info;
}

DeviceClass classify(std::string_view product, bool hasCoreVersion)
{
    static constexpr std::array<std::string_view, 3> cartridges = {
        "Ultimate II", "Ultimate II+", "Ultimate II+L"};
    static constexpr std::array<std::string_view, 3> machines = {
        "Ultimate 64", "Ultimate 64 Elite", "Ultimate 64-II"};
    for (const std::string_view name : cartridges) {
        if (product == name) {
            return DeviceClass::Cartridge;
        }
    }
    for (const std::string_view name : machines) {
        if (product == name) {
            return DeviceClass::Machine;
        }
    }
    // Commodore's build reportedly says "C64 Ultimate (MK1)" / "C64 Ultimate" (unverified).
    if (product.find("C64 Ultimate") != std::string_view::npos) {
        return DeviceClass::Machine;
    }
    if (hasCoreVersion) {
        return DeviceClass::Machine;
    }
    // "Ultimate" is the firmware's name for a product it can't tell; only U64 builds send
    // core_version, so without it this is a cartridge.
    if (product == "Ultimate") {
        return DeviceClass::Cartridge;
    }
    return DeviceClass::Unknown;
}

int compareFirmware(std::string_view a, std::string_view b)
{
    const Version va = splitVersion(a);
    const Version vb = splitVersion(b);
    const std::size_t count = std::max(va.numbers.size(), vb.numbers.size());
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned long x = i < va.numbers.size() ? va.numbers[i] : 0;
        const unsigned long y = i < vb.numbers.size() ? vb.numbers[i] : 0;
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    const int suffix = va.suffix.compare(vb.suffix);
    return suffix < 0 ? -1 : (suffix > 0 ? 1 : 0);
}

bool hasLastPageFix(std::string_view firmware)
{
    if (splitVersion(firmware).numbers.empty()) {
        return false;
    }
    return compareFirmware(firmware, targetFirmware) > 0;
}

std::optional<std::string> parseConfigCurrent(std::string_view json, std::string_view category,
                                              std::string_view item, std::string& error)
{
    const Doc doc = parseJson(json, error);
    if (!doc) {
        return std::nullopt;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        error = "not a JSON object";
        return std::nullopt;
    }
    yyjson_val* errors = yyjson_obj_get(root, "errors");
    if (yyjson_is_arr(errors) && yyjson_arr_size(errors) > 0) {
        yyjson_val* first = yyjson_arr_get_first(errors);
        error = yyjson_is_str(first) ? yyjson_get_str(first) : "the device reported an error";
        return std::nullopt;
    }
    yyjson_val* values = member(member(root, category), item);
    if (!yyjson_is_obj(values)) {
        error = "no " + std::string(category) + " / " + std::string(item) + " in the answer";
        return std::nullopt;
    }
    yyjson_val* current = yyjson_obj_get(values, "current");
    if (yyjson_is_str(current)) {
        return std::string(yyjson_get_str(current), yyjson_get_len(current));
    }
    if (yyjson_is_int(current)) {
        return yyjson_is_sint(current) ? std::to_string(yyjson_get_sint(current))
                                       : std::to_string(yyjson_get_uint(current));
    }
    if (yyjson_is_real(current)) {
        const double value = yyjson_get_real(current);
        if (std::isfinite(value)) {
            char text[32];
            std::snprintf(text, sizeof text, "%g", value);
            return std::string(text);
        }
    }
    error = std::string(item) + ": no current value";
    return std::nullopt;
}

} // namespace flipsid::ultimate
