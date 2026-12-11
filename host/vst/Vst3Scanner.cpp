#include "vst/Vst3Scanner.hpp"

#include "vst/Vst3Module.hpp"

#include "pluginterfaces/vst/ivstaudioprocessor.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#  include <windows.h>
#  include <shellapi.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <spawn.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
extern char** environ;
#endif

namespace hem::vst {

namespace fs = std::filesystem;

namespace {

constexpr const char* kProbeFlag    = "--hem-vst3-probe";
constexpr int         kCacheVersion = 1;
constexpr int         kMaxFolderDepth = 16;

// ---- tiny JSON reader/writer (the cache and the helper's result file) ----

struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind        kind = Kind::Null;
    bool        boolean = false;
    double      number  = 0.0;
    std::string text;
    std::vector<JsonValue>   items;          // array elements
    std::vector<std::string> memberNames;    // object: names ...
    std::vector<JsonValue>   memberValues;   // ... and their values, same order

    const JsonValue* member(std::string_view key) const {
        for (std::size_t i = 0; i < memberNames.size(); ++i)
            if (memberNames[i] == key) return &memberValues[i];
        return nullptr;
    }
    std::string stringOr(std::string_view key, std::string fallback = {}) const {
        const JsonValue* v = member(key);
        return (v && v->kind == Kind::String) ? v->text : fallback;
    }
    bool boolOr(std::string_view key, bool fallback) const {
        const JsonValue* v = member(key);
        return (v && v->kind == Kind::Bool) ? v->boolean : fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view text) : s_(text) {}

    bool parse(JsonValue& out) {
        if (!value(out, 0)) return false;
        skipSpace();
        return pos_ == s_.size();
    }

private:
    void skipSpace() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
            ++pos_;
    }
    bool literal(std::string_view word) {
        if (s_.substr(pos_, word.size()) != word) return false;
        pos_ += word.size();
        return true;
    }
    static void appendUtf8(std::string& out, unsigned long cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool hex4(unsigned long& out) {
        if (pos_ + 4 > s_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9')      out |= static_cast<unsigned long>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<unsigned long>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<unsigned long>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c != '\\') { out.push_back(c); continue; }
            if (pos_ >= s_.size()) return false;
            const char e = s_[pos_++];
            switch (e) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    unsigned long cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && s_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        unsigned long low = 0;
                        if (!hex4(low)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(JsonValue& out, int depth) {
        if (depth > 32) return false;
        skipSpace();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            out.kind = JsonValue::Kind::Object;
            skipSpace();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            for (;;) {
                skipSpace();
                std::string key;
                if (!string(key)) return false;
                skipSpace();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                JsonValue child;
                if (!value(child, depth + 1)) return false;
                out.memberNames.push_back(std::move(key));
                out.memberValues.push_back(std::move(child));
                skipSpace();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++pos_;
            out.kind = JsonValue::Kind::Array;
            skipSpace();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            for (;;) {
                JsonValue child;
                if (!value(child, depth + 1)) return false;
                out.items.push_back(std::move(child));
                skipSpace();
                if (pos_ >= s_.size()) return false;
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
        }
        if (c == '"') {
            out.kind = JsonValue::Kind::String;
            return string(out.text);
        }
        if (literal("true"))  { out.kind = JsonValue::Kind::Bool; out.boolean = true;  return true; }
        if (literal("false")) { out.kind = JsonValue::Kind::Bool; out.boolean = false; return true; }
        if (literal("null"))  { out.kind = JsonValue::Kind::Null; return true; }
        // number
        const std::size_t start = pos_;
        while (pos_ < s_.size() &&
               (std::isdigit(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '-' ||
                s_[pos_] == '+' || s_[pos_] == '.' || s_[pos_] == 'e' || s_[pos_] == 'E'))
            ++pos_;
        if (pos_ == start) return false;
        const std::string digits(s_.substr(start, pos_ - start));
        char* end = nullptr;
        out.number = std::strtod(digits.c_str(), &end);
        if (end == digits.c_str()) return false;
        out.kind = JsonValue::Kind::Number;
        return true;
    }

    std::string_view s_;
    std::size_t      pos_ = 0;
};

std::string jsonQuote(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char c : text) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned>(static_cast<unsigned char>(c)));
                    out += buf;
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
    return out;
}

// ---- module <-> JSON ------------------------------------------------------

std::string moduleToJson(const ScannedModule& m, std::string_view indent) {
    std::ostringstream o;
    const std::string in1 = std::string(indent) + "  ";
    const std::string in2 = in1 + "  ";
    o << indent << "{\n";
    o << in1 << "\"path\": " << jsonQuote(pathToUtf8(m.path)) << ",\n";
    // 64-bit values are stored as text: JSON numbers cannot hold them exactly.
    o << in1 << "\"mtime\": \"" << m.modifiedTime << "\",\n";
    o << in1 << "\"size\": \"" << m.fileSize << "\",\n";
    o << in1 << "\"loaded\": " << (m.loaded ? "true" : "false") << ",\n";
    o << in1 << "\"error\": " << jsonQuote(m.error) << ",\n";
    o << in1 << "\"plugins\": [";
    for (std::size_t i = 0; i < m.plugins.size(); ++i) {
        const PluginDescription& p = m.plugins[i];
        o << (i == 0 ? "\n" : ",\n") << in2 << "{"
          << "\"name\": " << jsonQuote(p.name)
          << ", \"vendor\": " << jsonQuote(p.vendor)
          << ", \"version\": " << jsonQuote(p.version)
          << ", \"subCategories\": " << jsonQuote(p.subCategories)
          << ", \"classUid\": " << jsonQuote(p.classUid)
          << ", \"sdkVersion\": " << jsonQuote(p.sdkVersion)
          << ", \"isInstrument\": " << (p.isInstrument ? "true" : "false") << "}";
    }
    if (!m.plugins.empty()) o << "\n" << in1;
    o << "]\n" << indent << "}";
    return o.str();
}

bool moduleFromJson(const JsonValue& v, ScannedModule& m) {
    if (v.kind != JsonValue::Kind::Object) return false;
    const JsonValue* path = v.member("path");
    if (!path || path->kind != JsonValue::Kind::String) return false;
    m.path         = pathFromUtf8(path->text);
    m.modifiedTime = std::strtoll(v.stringOr("mtime", "0").c_str(), nullptr, 10);
    m.fileSize     = std::strtoull(v.stringOr("size", "0").c_str(), nullptr, 10);
    m.loaded       = v.boolOr("loaded", false);
    m.error        = v.stringOr("error");
    m.plugins.clear();
    if (const JsonValue* list = v.member("plugins");
        list && list->kind == JsonValue::Kind::Array) {
        for (const JsonValue& item : list->items) {
            if (item.kind != JsonValue::Kind::Object) return false;
            PluginDescription p;
            p.name          = item.stringOr("name");
            p.vendor        = item.stringOr("vendor");
            p.version       = item.stringOr("version");
            p.subCategories = item.stringOr("subCategories");
            p.classUid      = item.stringOr("classUid");
            p.sdkVersion    = item.stringOr("sdkVersion");
            p.isInstrument  = item.boolOr("isInstrument", false);
            p.modulePath    = m.path;
            if (p.classUid.size() != 32) return false;
            m.plugins.push_back(std::move(p));
        }
    }
    return true;
}

bool readTextFile(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream buf;
    buf << in.rdbuf();
    out = buf.str();
    return true;
}

// Write to a side file first, then swap it in, so a crash or power cut
// half-way through never leaves a damaged file behind.
bool writeTextFileAtomically(const fs::path& file, const std::string& text) {
    std::error_code ec;
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(file, ec);
        fs::rename(tmp, file, ec);
    }
    return !ec;
}

// ---- finding .vst3 entries on disk ---------------------------------------

bool hasVst3Extension(const fs::path& p) {
    std::string ext = pathToUtf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".vst3";
}

std::string cacheKey(const fs::path& p) {
    std::error_code ec;
    fs::path resolved = fs::weakly_canonical(p, ec);
    if (ec) resolved = p;
    return pathToUtf8(resolved);
}

void walkFolder(const fs::path& folder, int depth, std::vector<fs::path>& found) {
    if (depth > kMaxFolderDepth) return;
    std::error_code ec;
    fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
    if (ec) return;
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path entry = it->path();
        if (hasVst3Extension(entry)) {
            found.push_back(entry);     // a bundle folder is one plugin: do not look inside
            continue;
        }
        std::error_code typeEc;
        if (fs::is_directory(entry, typeEc)) walkFolder(entry, depth + 1, found);
    }
}

std::vector<fs::path> collectCandidates(const ScanOptions& options) {
    std::vector<fs::path> roots;
    if (options.includeDefaultFolders) roots = defaultVst3Folders();
    roots.insert(roots.end(), options.extraPaths.begin(), options.extraPaths.end());

    std::vector<fs::path> found;
    for (const fs::path& root : roots) {
        if (root.empty()) continue;
        std::error_code ec;
        if (hasVst3Extension(root)) {
            if (fs::exists(root, ec)) found.push_back(root);
        } else if (fs::is_directory(root, ec)) {
            walkFolder(root, 0, found);
        }
    }

    // The same plugin reached through two roots is listed once.
    std::vector<fs::path> unique;
    std::set<std::string> seen;
    for (const fs::path& p : found)
        if (seen.insert(cacheKey(p)).second) unique.push_back(p);
    std::sort(unique.begin(), unique.end(), [](const fs::path& a, const fs::path& b) {
        return pathToUtf8(a) < pathToUtf8(b);
    });
    return unique;
}

std::int64_t fileTimeStamp(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return 0;
    return static_cast<std::int64_t>(t.time_since_epoch().count());
}

// Identity of a plugin on disk for the cache: newest time stamp and total
// size of its binaries. For a bundle folder that is every file directly
// under Contents/<architecture>/.
void fingerprint(const fs::path& p, std::int64_t& mtime, std::uint64_t& size) {
    mtime = 0;
    size  = 0;
    std::error_code ec;
    if (!fs::is_directory(p, ec)) {
        mtime = fileTimeStamp(p);
        const auto s = fs::file_size(p, ec);
        size = ec ? 0 : static_cast<std::uint64_t>(s);
        return;
    }
    mtime = fileTimeStamp(p);
    fs::directory_iterator archIt(p / "Contents", ec);
    if (ec) return;
    const fs::directory_iterator end;
    for (; archIt != end; archIt.increment(ec)) {
        if (ec) break;
        std::error_code inner;
        fs::directory_iterator fileIt(archIt->path(), inner);
        if (inner) continue;
        for (; fileIt != end; fileIt.increment(inner)) {
            if (inner) break;
            std::error_code fe;
            if (!fs::is_regular_file(fileIt->path(), fe)) continue;
            mtime = std::max(mtime, fileTimeStamp(fileIt->path()));
            const auto s = fs::file_size(fileIt->path(), fe);
            if (!fe) size += static_cast<std::uint64_t>(s);
        }
    }
}

// ---- running the helper process ------------------------------------------

std::atomic<unsigned> g_probeSerial{0};

fs::path probeResultFile() {
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec);
    if (ec) dir = fs::current_path(ec);
    return dir / ("hem_vst3_probe_" + std::to_string(pid) + "_" +
                  std::to_string(g_probeSerial.fetch_add(1)) + ".json");
}

struct ProbeExit {
    bool        started  = false;
    bool        timedOut = false;
    bool        crashed  = false;   // ended by a signal / Windows exception
    long        code     = 0;       // exit code, signal number or exception code
};

#ifdef _WIN32

std::wstring quoteArgument(const std::wstring& arg) {
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(c);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

ProbeExit runProbeProcess(const fs::path& exe, const fs::path& pluginPath,
                          const fs::path& resultFile, int timeoutMs) {
    ProbeExit result;
    std::wstring commandLine = quoteArgument(exe.wstring()) + L" --hem-vst3-probe " +
                               quoteArgument(pluginPath.wstring()) + L" " +
                               quoteArgument(resultFile.wstring());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return result;
    result.started = true;
    const DWORD waited = WaitForSingleObject(
        process.hProcess, timeoutMs > 0 ? static_cast<DWORD>(timeoutMs) : INFINITE);
    if (waited != WAIT_OBJECT_0) {
        result.timedOut = true;
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
    } else {
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        result.code = static_cast<long>(code);
        // Unhandled Windows exceptions end the process with an NTSTATUS
        // error code (0xC0000005 = access violation, and so on).
        result.crashed = (code & 0xC0000000u) == 0xC0000000u;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return result;
}

#else

ProbeExit runProbeProcess(const fs::path& exe, const fs::path& pluginPath,
                          const fs::path& resultFile, int timeoutMs) {
    ProbeExit result;
    std::string a0 = exe.string();
    std::string a1 = kProbeFlag;
    std::string a2 = pluginPath.string();
    std::string a3 = resultFile.string();
    char* argv[] = {a0.data(), a1.data(), a2.data(), a3.data(), nullptr};

    // The helper's own chatter (and any crash report) is not our output.
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return result;
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, a0.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) return result;
    result.started = true;

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 0);
    int status = 0;
    for (;;) {
        const pid_t done = waitpid(pid, &status, timeoutMs > 0 ? WNOHANG : 0);
        if (done == pid) break;
        if (done < 0) { result.crashed = true; return result; }
        if (std::chrono::steady_clock::now() >= deadline) {
            result.timedOut = true;
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return result;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (WIFSIGNALED(status)) {
        result.crashed = true;
        result.code    = WTERMSIG(status);
    } else if (WIFEXITED(status)) {
        result.code = WEXITSTATUS(status);
    }
    return result;
}

#endif

ScannedModule probeOutOfProcess(const fs::path& pluginPath, const ScanOptions& options) {
    ScannedModule m;
    m.path = pluginPath;
    const fs::path resultFile = probeResultFile();
    std::error_code ec;
    fs::remove(resultFile, ec);

    const ProbeExit outcome =
        runProbeProcess(options.probeExecutable, pluginPath, resultFile,
                        options.probeTimeoutMs);

    char reason[160];
    if (!outcome.started) {
        m.error = "could not start the plugin-loading helper (" +
                  pathToUtf8(options.probeExecutable) + ")";
    } else if (outcome.timedOut) {
        std::snprintf(reason, sizeof(reason),
                      "the plugin did not finish loading within %d ms and was stopped",
                      options.probeTimeoutMs);
        m.error = reason;
    } else if (outcome.crashed) {
#ifdef _WIN32
        std::snprintf(reason, sizeof(reason),
                      "the plugin crashed while loading (Windows exception 0x%08lX)",
                      static_cast<unsigned long>(outcome.code));
#else
        std::snprintf(reason, sizeof(reason),
                      "the plugin crashed while loading (signal %ld)", outcome.code);
#endif
        m.error = reason;
    } else {
        std::string text;
        JsonValue   json;
        ScannedModule parsed;
        if (outcome.code == 0 && readTextFile(resultFile, text) &&
            JsonParser(text).parse(json) && moduleFromJson(json, parsed)) {
            parsed.path = pluginPath;
            for (auto& p : parsed.plugins) p.modulePath = pluginPath;
            m = std::move(parsed);
        } else {
            std::snprintf(reason, sizeof(reason),
                          "the plugin-loading helper stopped without a result (exit code %ld); "
                          "the plugin most likely crashed while loading",
                          outcome.code);
            m.error = reason;
        }
    }
    fs::remove(resultFile, ec);
    if (!m.error.empty()) {
        m.loaded = false;
        m.plugins.clear();
    }
    return m;
}

} // namespace

// ---- public API -----------------------------------------------------------

std::string pathToUtf8(const fs::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path pathFromUtf8(std::string_view utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

fs::path currentExecutablePath() {
#ifdef _WIN32
    std::wstring buffer(1024, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(),
                                           static_cast<DWORD>(buffer.size()));
        if (n == 0) return {};
        if (n < buffer.size()) {
            buffer.resize(n);
            return fs::path(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : p;
#endif
}

std::vector<fs::path> defaultVst3Folders() {
    std::vector<fs::path> folders;
#ifdef _WIN32
    // "Program Files" can live on another drive or under another name.
    auto fromEnvironment = [](const wchar_t* name, const wchar_t* fallback) {
        wchar_t buffer[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(name, buffer, MAX_PATH);
        return (n > 0 && n < MAX_PATH) ? fs::path(buffer) : fs::path(fallback);
    };
    folders.push_back(fromEnvironment(L"CommonProgramFiles", L"C:\\Program Files\\Common Files") /
                      "VST3");
    folders.push_back(fromEnvironment(L"ProgramFiles", L"C:\\Program Files") / "VST3");
#else
    if (const char* home = std::getenv("HOME"); home && *home)
        folders.push_back(fs::path(home) / ".vst3");
    folders.emplace_back("/usr/lib/vst3");
    folders.emplace_back("/usr/local/lib/vst3");
#endif
    return folders;
}

ScannedModule inspectModule(const fs::path& path) {
    ScannedModule m;
    m.path = path;
    fingerprint(path, m.modifiedTime, m.fileSize);

    std::string error;
    detail::ModulePtr binary = detail::acquireModule(path, error);
    if (!binary) {
        m.error = error;
        return m;
    }
    try {
        const auto& factory = binary->getFactory();
        const std::string factoryVendor = factory.info().vendor();
        for (const auto& info : factory.classInfos()) {
            if (info.category() != kVstAudioEffectClass) continue;
            PluginDescription p;
            p.name          = info.name();
            p.vendor        = info.vendor().empty() ? factoryVendor : info.vendor();
            p.version       = info.version();
            p.subCategories = info.subCategoriesString();
            p.classUid      = info.ID().toString();
            p.sdkVersion    = info.sdkVersion();
            p.modulePath    = path;
            const auto& cats = info.subCategories();
            p.isInstrument =
                std::find(cats.begin(), cats.end(), std::string("Instrument")) != cats.end();
            m.plugins.push_back(std::move(p));
        }
    } catch (const std::exception& e) {
        m.plugins.clear();
        m.error = std::string("the plugin threw an exception while listing its contents: ") +
                  e.what();
        return m;
    } catch (...) {
        m.plugins.clear();
        m.error = "the plugin threw an unknown exception while listing its contents";
        return m;
    }
    if (m.plugins.empty()) {
        m.error = "the file loaded but contains no audio effect or instrument";
        return m;
    }
    m.loaded = true;
    return m;
}

ScanReport scanVst3(const ScanOptions& options) {
    ScanReport report;

    // Previous results, keyed by resolved path.
    std::map<std::string, ScannedModule> cached;
    if (!options.cacheFile.empty() && !options.ignoreCache) {
        std::string text;
        JsonValue   json;
        if (readTextFile(options.cacheFile, text) && JsonParser(text).parse(json) &&
            json.kind == JsonValue::Kind::Object) {
            const JsonValue* version = json.member("version");
            const JsonValue* modules = json.member("modules");
            if (version && version->kind == JsonValue::Kind::Number &&
                static_cast<int>(version->number) == kCacheVersion && modules &&
                modules->kind == JsonValue::Kind::Array) {
                for (const JsonValue& item : modules->items) {
                    ScannedModule m;
                    if (moduleFromJson(item, m)) cached[cacheKey(m.path)] = std::move(m);
                }
            }
        }
    }

    for (const fs::path& candidate : collectCandidates(options)) {
        std::int64_t  mtime = 0;
        std::uint64_t size  = 0;
        fingerprint(candidate, mtime, size);

        if (auto hit = cached.find(cacheKey(candidate));
            hit != cached.end() && hit->second.modifiedTime == mtime &&
            hit->second.fileSize == size) {
            ScannedModule m = hit->second;
            m.path      = candidate;
            m.fromCache = true;
            for (auto& p : m.plugins) p.modulePath = candidate;
            report.modules.push_back(std::move(m));
            ++report.modulesFromCache;
            continue;
        }

        ScannedModule m = options.probeExecutable.empty()
                              ? inspectModule(candidate)
                              : probeOutOfProcess(candidate, options);
        m.path         = candidate;
        m.modifiedTime = mtime;
        m.fileSize     = size;
        m.fromCache    = false;
        report.modules.push_back(std::move(m));
        ++report.modulesLoaded;
    }

    if (!options.cacheFile.empty()) {
        std::string text = "{\n  \"version\": " + std::to_string(kCacheVersion) +
                           ",\n  \"modules\": [";
        for (std::size_t i = 0; i < report.modules.size(); ++i)
            text += (i == 0 ? "\n" : ",\n") + moduleToJson(report.modules[i], "    ");
        text += report.modules.empty() ? "]\n}\n" : "\n  ]\n}\n";
        report.cacheWritten = writeTextFileAtomically(options.cacheFile, text);
    }
    return report;
}

std::uint64_t pluginBinaryLoadCount() noexcept { return detail::moduleLoadCount(); }

ScanReport rescanVst3(ScanOptions options) {
    options.ignoreCache = true;
    return scanVst3(options);
}

std::vector<PluginDescription> ScanReport::plugins() const {
    std::vector<PluginDescription> all;
    for (const ScannedModule& m : modules)
        if (m.loaded) all.insert(all.end(), m.plugins.begin(), m.plugins.end());
    return all;
}

std::vector<ScannedModule> ScanReport::failures() const {
    std::vector<ScannedModule> bad;
    for (const ScannedModule& m : modules)
        if (!m.loaded) bad.push_back(m);
    return bad;
}

const PluginDescription* ScanReport::findByName(std::string_view name) const {
    for (const ScannedModule& m : modules)
        if (m.loaded)
            for (const PluginDescription& p : m.plugins)
                if (p.name == name) return &p;
    return nullptr;
}

const PluginDescription* ScanReport::findByUid(std::string_view classUid) const {
    for (const ScannedModule& m : modules)
        if (m.loaded)
            for (const PluginDescription& p : m.plugins)
                if (p.classUid == classUid) return &p;
    return nullptr;
}

bool runProbeIfRequested(int argc, char** argv, int& exitCode) {
    if (argc < 2 || argv == nullptr || argv[1] == nullptr ||
        std::strcmp(argv[1], kProbeFlag) != 0)
        return false;

    fs::path pluginPath;
    fs::path resultFile;
#ifdef _WIN32
    // Read the wide command line: argv cannot carry every Windows file name.
    int       wideCount = 0;
    wchar_t** wide      = CommandLineToArgvW(GetCommandLineW(), &wideCount);
    if (wide != nullptr && wideCount >= 4) {
        pluginPath = fs::path(wide[2]);
        resultFile = fs::path(wide[3]);
    }
    if (wide != nullptr) LocalFree(wide);
    // A crashing plugin must end this helper quietly, not pop up a dialog.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#else
    if (argc >= 4) {
        pluginPath = fs::path(argv[2]);
        resultFile = fs::path(argv[3]);
    }
#endif
    if (pluginPath.empty() || resultFile.empty()) {
        exitCode = 2;
        return true;
    }
    const ScannedModule m = inspectModule(pluginPath);
    exitCode = writeTextFileAtomically(resultFile, moduleToJson(m, "") + "\n") ? 0 : 3;
    return true;
}

} // namespace hem::vst
