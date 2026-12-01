#include "web_doctor.h"
#include "telemetry.h"
#include <ESPAsyncWebServer.h>

namespace {

struct WebDoctorAsset {
    const char *path;
    const char *contentType;
    const uint8_t *data;
    size_t size;
    const uint8_t *gzipData;
    size_t gzipSize;
};

#ifdef PLATFORMIO
#include <web_doctor_assets.generated.h>
#else
#include "web_doctor_assets.generated.h"
#endif

const WebDoctorAsset *findAsset(const String &url)
{
    const char *path = url == "/" ? "/index.html" : url.c_str();
    for (const auto &asset : webDoctorAssets)
        if (strcmp(path, asset.path) == 0) return &asset;
    return nullptr;
}

bool acceptsGzip(const AsyncWebServerRequest &request)
{
    const auto *header = request.getHeader("Accept-Encoding");
    if (!header) return false;
    const String &value = header->value();
    for (unsigned start = 0; start < value.length();) {
        const int comma = value.indexOf(',', start);
        const unsigned end = comma < 0 ? value.length() : static_cast<unsigned>(comma);
        String encoding = value.substring(start, end);
        const int separator = encoding.indexOf(';');
        String name = separator < 0 ? encoding : encoding.substring(0, separator);
        name.trim();
        if (name.equalsIgnoreCase("gzip")) {
            if (separator < 0) return true;
            String quality = encoding.substring(separator + 1);
            quality.trim();
            quality.toLowerCase();
            return quality.startsWith("q=") && quality.substring(2).toFloat() > 0;
        }
        start = end + 1;
    }
    return false;
}

class WebDoctorHandler final : public AsyncWebHandler {
    bool canHandle(AsyncWebServerRequest *request) const override
    {
        return request->method() == HTTP_GET && findAsset(request->url());
    }

    void handleRequest(AsyncWebServerRequest *request) override
    {
        const auto &asset = *findAsset(request->url());
        const bool useGzip = asset.gzipData && acceptsGzip(*request);
        auto *response = request->beginResponse(200, asset.contentType,
            useGzip ? asset.gzipData : asset.data, useGzip ? asset.gzipSize : asset.size);
        if (asset.gzipData) response->addHeader("Vary", "Accept-Encoding");
        if (useGzip) response->addHeader("Content-Encoding", "gzip");
        response->addHeader("Cache-Control", "no-cache");
        response->addHeader("X-HyGrow-Web-Doctor-Version", HYGROW_FIRMWARE_VERSION);
        request->send(response);
    }
};

}

void registerWebDoctor(AsyncWebServer &server)
{
    server.addHandler(new WebDoctorHandler());
}
