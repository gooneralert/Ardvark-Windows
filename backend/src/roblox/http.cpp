#include "dm.hpp"
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <string>
#include <vector>

// WinHTTP port of the mac libcurl client. Same Response semantics: status
// code, status message, headers map, body and ok (2xx).

namespace script {
namespace http {

namespace {

struct Url {
    bool secure = false;
    std::wstring host;
    INTERNET_PORT port = 0;
    std::wstring path;
};

std::wstring widen(const std::string& text) {
    if (text.empty())
        return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        std::wstring fallback;
        fallback.reserve(text.size());
        for (unsigned char c : text)
            fallback.push_back(static_cast<wchar_t>(c));
        return fallback;
    }
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty())
        return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

bool parseUrl(const std::string& url, Url& out) {
    auto scheme = url.find("://");
    if (scheme == std::string::npos)
        return false;

    std::string name = url.substr(0, scheme);
    for (char& c : name)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (name == "https") out.secure = true;
    else if (name != "http") return false;

    auto start = scheme + 3;
    auto end = url.find_first_of("/?#", start);
    std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    std::string rest = end == std::string::npos ? std::string{} : url.substr(end);

    if (auto at = authority.rfind('@'); at != std::string::npos)
        authority = authority.substr(at + 1);

    std::string host;
    std::string portText;
    if (!authority.empty() && authority.front() == '[') {
        auto close = authority.find(']');
        if (close == std::string::npos)
            return false;
        host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':')
            portText = authority.substr(close + 2);
    } else {
        auto colon = authority.rfind(':');
        if (colon != std::string::npos && authority.find(':') == colon) {
            host = authority.substr(0, colon);
            portText = authority.substr(colon + 1);
        } else {
            host = authority;
        }
    }
    if (host.empty())
        return false;

    int port = 0;
    if (!portText.empty()) {
        auto result = std::from_chars(portText.data(), portText.data() + portText.size(), port);
        if (result.ec != std::errc{} || result.ptr != portText.data() + portText.size() || port <= 0 || port > 65535)
            return false;
    }

    out.host = widen(host);
    out.port = port ? static_cast<INTERNET_PORT>(port)
                    : static_cast<INTERNET_PORT>(out.secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);
    if (rest.empty())
        rest = "/";
    if (rest.front() != '/')
        rest.insert(rest.begin(), '/');
    out.path = widen(rest);
    return true;
}

std::string trim(const std::string& text) {
    auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return {};
    auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

void parseHeaders(const std::string& raw, std::map<std::string, std::string>& out) {
    out.clear();
    size_t start = 0;
    while (start < raw.size()) {
        auto end = raw.find("\r\n", start);
        std::string line = raw.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? raw.size() : end + 2;
        if (line.empty() || line.rfind("HTTP/", 0) == 0)
            continue;
        auto colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        auto key = trim(line.substr(0, colon));
        auto value = trim(line.substr(colon + 1));
        if (!key.empty())
            out[std::move(key)] = std::move(value);
    }
}

} // namespace

Response request(const std::string& method, const std::string& url, const std::map<std::string, std::string>& headers, const std::string& body) {
    Response result;

    Url parsed;
    if (!parseUrl(url, parsed))
        return result;

#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    HINTERNET session = WinHttpOpen(L"Ardvark/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
#else
    HINTERNET session = nullptr;
#endif
    if (!session)
        session = WinHttpOpen(L"Ardvark/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
        return result;

    DWORD timeout = 30000;
    WinHttpSetTimeouts(session, timeout, timeout, timeout, timeout);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
#ifdef WINHTTP_OPTION_DECOMPRESSION
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(session, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
#endif

    HINTERNET connect = WinHttpConnect(session, parsed.host.c_str(), parsed.port, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        return result;
    }

    auto close = [&] {
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
        connect = nullptr;
        session = nullptr;
    };

    std::string verbText = method.empty() ? "GET" : method;
    for (char& c : verbText)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::wstring verb = widen(verbText);

    HINTERNET request = WinHttpOpenRequest(connect, verb.c_str(), parsed.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, parsed.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        close();
        return result;
    }

    auto finish = [&] {
        WinHttpCloseHandle(request);
        request = nullptr;
        close();
    };

    std::string headerText;
    for (const auto& [key, value] : headers) {
        if (key.empty())
            continue;
        headerText += key + ": " + value + "\r\n";
    }
    std::wstring headerWide = widen(headerText);

    LPVOID headerPtr = headerWide.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerWide.data();
    DWORD headerLen = headerWide.empty() ? 0 : static_cast<DWORD>(headerWide.size());
    LPVOID bodyPtr = WINHTTP_NO_REQUEST_DATA;
    DWORD bodyLen = 0;
    if (!body.empty() && verbText != "GET" && verbText != "HEAD") {
        bodyPtr = const_cast<char*>(body.data());
        bodyLen = static_cast<DWORD>(body.size());
    }

    if (!WinHttpSendRequest(request, static_cast<LPCWSTR>(headerPtr), headerLen, bodyPtr, bodyLen, bodyLen, 0) || !WinHttpReceiveResponse(request, nullptr)) {
        finish();
        return result;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);

    wchar_t reason[256]{};
    DWORD reasonSize = sizeof(reason);
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_TEXT, WINHTTP_HEADER_NAME_BY_INDEX, reason, &reasonSize, WINHTTP_NO_HEADER_INDEX))
        result.message = narrow(reason);

    DWORD rawSize = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &rawSize, WINHTTP_NO_HEADER_INDEX);
    if (rawSize > 0) {
        std::wstring raw(rawSize / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &rawSize, WINHTTP_NO_HEADER_INDEX))
            parseHeaders(narrow(raw), result.headers);
    }

    bool complete = true;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            complete = false;
            break;
        }
        if (available == 0)
            break;
        std::string chunk(available, '\0');
        DWORD got = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &got)) {
            complete = false;
            break;
        }
        if (got == 0)
            break;
        result.body.append(chunk.data(), got);
    }

    finish();

    if (!complete)
        return result;

    result.status = static_cast<int>(status);
    result.ok = result.status >= 200 && result.status < 300;
    return result;
}

}
}
