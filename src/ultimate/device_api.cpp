// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ultimate/device_api.h>

#include <yyjson.h>

#include <cstdio>
#include <utility>

namespace flipsid::ultimate {

namespace {

// The first entry of the answer's "errors" array, or empty: the firmware's own reason
// ("SID File Memory Rollover").
std::string firstError(std::string_view body)
{
    if (body.empty() || body.front() != '{') {
        return {};
    }
    yyjson_doc* doc = yyjson_read(body.data(), body.size(), 0);
    if (doc == nullptr) {
        return {};
    }
    std::string text;
    yyjson_val* errors = yyjson_obj_get(yyjson_doc_get_root(doc), "errors");
    yyjson_val* first = yyjson_arr_get_first(errors);
    if (yyjson_is_str(first)) {
        text.assign(yyjson_get_str(first), yyjson_get_len(first));
    }
    yyjson_doc_free(doc);
    return text;
}

std::string statusError(int status, std::string_view body, bool infoCall)
{
    std::string text = "HTTP " + std::to_string(status);
    if (status == 403) {
        return text + ": Forbidden (wrong or missing password?)";
    }
    // Unknown routes, and routes not built into this product, are a 404 with no body.
    if (status == 404 && body.empty()) {
        return infoCall ? "firmware 3.11 or older (no /v1/info)"
                        : text + ": not available on this firmware or product";
    }
    const std::string reason = firstError(body);
    return reason.empty() ? text : text + ": " + reason;
}

std::string hex4(std::uint16_t value)
{
    char text[8];
    std::snprintf(text, sizeof text, "%04X", static_cast<unsigned>(value));
    return text;
}

class RestApi final : public DeviceApi {
public:
    RestApi(Endpoint endpoint, http::Timeouts timeouts, const http::CancelToken* cancel)
        : endpoint_(std::move(endpoint)), timeouts_(timeouts), cancel_(cancel)
    {
    }

    ApiResult info() override { return call("GET", "/v1/info", {}, {}, true); }

    ApiResult configItem(std::string_view category, std::string_view item) override
    {
        return call("GET", configPath(category, item), {}, {});
    }

    ApiResult setConfigItem(std::string_view category, std::string_view item,
                            std::string_view value) override
    {
        return call("PUT", configPath(category, item) + "?value=" + http::encodeQueryValue(value),
                    {}, {});
    }

    ApiResult sidplay(std::span<const std::uint8_t> sid, std::string_view fileName,
                      std::uint32_t songnr) override
    {
        const http::MultipartPart part{
            "file", std::string(fileName), "application/octet-stream",
            std::string_view(reinterpret_cast<const char*>(sid.data()), sid.size())};
        http::Multipart body = http::buildMultipart(std::span(&part, 1));
        return call("POST", "/v1/runners:sidplay?songnr=" + std::to_string(songnr),
                    std::move(body.contentType), std::move(body.body));
    }

    ApiResult reset() override { return call("PUT", "/v1/machine:reset", {}, {}); }

    ApiResult readMemory(std::uint16_t address, std::uint16_t length) override
    {
        return call("GET",
                    "/v1/machine:readmem?address=" + hex4(address) +
                        "&length=" + std::to_string(length),
                    {}, {});
    }

private:
    static std::string configPath(std::string_view category, std::string_view item)
    {
        return "/v1/configs/" + http::encodePathSegment(category) + "/" +
               http::encodePathSegment(item);
    }

    ApiResult call(std::string method, std::string target, std::string contentType,
                   std::string body, bool infoCall = false)
    {
        http::Request request;
        request.method = std::move(method);
        request.host = endpoint_.host;
        request.port = endpoint_.port;
        request.target = std::move(target);
        request.headers.push_back({"X-Password", endpoint_.password});
        request.contentType = std::move(contentType);
        request.body = std::move(body);

        http::Response response = http::perform(request, timeouts_, cancel_);
        ApiResult result;
        result.failure = response.failure;
        result.status = response.status;
        result.body = std::move(response.body);
        if (!response.ok()) {
            result.error = response.error.empty() ? http::describe(response.failure)
                                                  : std::move(response.error);
        } else if (!result.ok()) {
            result.error = statusError(result.status, result.body, infoCall);
        }
        return result;
    }

    Endpoint endpoint_;
    http::Timeouts timeouts_;
    const http::CancelToken* cancel_;
};

} // namespace

std::unique_ptr<DeviceApi> makeRestApi(Endpoint endpoint, http::Timeouts timeouts,
                                       const http::CancelToken* cancel)
{
    return std::make_unique<RestApi>(std::move(endpoint), timeouts, cancel);
}

} // namespace flipsid::ultimate
