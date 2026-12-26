// Newer versions (src/launcher/Update.h, Json.h) against a made-up GitHub. Run:
//   build\bin\update_selftest.exe
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "launcher/Update.h"
#include "launcher_fakes.h"

using namespace rv;
using namespace rv::update;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct FakeHttp : Http {
    std::map<std::string, std::string> pages;  // host + path
    std::vector<std::string> asked;
    bool Get(const std::string& host, const std::string& path, size_t limit, std::string* body, std::string* error, bool (*progress)(void*, size_t, size_t),
             void* context) override {
        asked.push_back(host + path);
        const auto it = pages.find(host + path);
        if (it == pages.end()) {
            *error = "no answer from GitHub (offline?)";
            return false;
        }
        if (it->second.size() > limit) {
            *error = "the answer is larger than allowed";
            return false;
        }
        if (progress && !progress(context, it->second.size(), it->second.size())) {
            *error = "stopped";
            return false;
        }
        *body = it->second;
        return true;
    }
};

std::string Asset(const std::string& name, size_t size, const std::string& digest) {
    return "{\"name\":\"" + name + "\",\"size\":" + std::to_string(size) + ",\"digest\":" + (digest.empty() ? "null" : "\"sha256:" + digest + "\"") +
           ",\"browser_download_url\":\"https://evil.example/x.zip\"}";
}
std::string Entry(const std::string& tag, const std::string& notes, const std::vector<std::string>& assets, bool draft = false) {
    std::string t = "{\"tag_name\":\"" + tag + "\",\"draft\":" + (draft ? "true" : "false") + ",\"prerelease\":true,\"body\":\"" + notes + "\",\"assets\":[";
    for (size_t i = 0; i < assets.size(); ++i) t += (i ? "," : "") + assets[i];
    return t + "]}";
}

const std::string kList = std::string(kApiHost) + kReleasesPath;

struct Made {
    std::string zip, sha;
};
Made Publish(FakeHttp& http, const std::string& version) {
    Made m;
    m.zip = fakes::MakeZip(fakes::Release(version));
    m.sha = archive::Sha256Hex(m.zip);
    const std::string folder = std::string(kDownloadHost) + kDownloadPath + "v" + version + "/";
    http.pages[folder + "RubiconVR-v" + version + ".zip"] = m.zip;
    http.pages[folder + kSumsFile] = m.sha + "  RubiconVR-v" + version + ".zip\n";
    return m;
}

int Order(const char* a, const char* b) { return Compare(ParseVersion(a), ParseVersion(b)); }

}  // namespace

int main() {
    Check(Order("v0.1.0-rc1", "v0.1.0-rc2") < 0 && Order("0.1.0-rc9", "0.1.0-rc10") < 0 && Order("0.1.0-rc10", "0.1.0") < 0 && Order("0.1.0", "0.1.1-rc1") < 0 &&
              Order("0.9.0", "0.10.0") < 0 && Order("v1.0.0", "1.0.0") == 0,
          "versions in order: rc1, rc2, rc10, the final one, the next");
    Check(StageOf("0.1.0-rc2") == L"Alpha release candidate 2" && StageOf("0.1.0-rc12") == L"Alpha release candidate 12" && StageOf("0.1.0") == L"Alpha" && StageOf("dev") == L"Alpha", "the stage comes out of the version");
    Check(TitleOf("0.1.0") == L"v0.1.0: Another Fried Merc" && TitleOf("v0.1.1") == L"v0.1.1: Another Fried Merc" && TitleOf("0.1.2") == L"v0.1.2: Coral Convergence" && TitleOf("0.1.3") == L"v0.1.3: Coral Convergence" && TitleOf("0.2.0") == L"v0.2.0" && TitleOf("dev") == L"dev", "the front page's title: the version and its name, and none of an older one");
    Check(!ParseVersion("nightly").ok && !ParseVersion("v1.2").ok && !ParseVersion("v1.2.3-").ok && !ParseVersion("v1.2.3-a/b").ok, "a tag that is no version is none");
    Check(HostAllowed("release-assets.githubusercontent.com") && !HostAllowed("github.com.evil.example") && !HostAllowed("raw.githubusercontent.com"), "only GitHub's hosts for releases");
    Check(HttpsHost("https://github.com/x") == "github.com" && HttpsHost("http://github.com/x").empty() && HttpsHost("https://github.com@evil.example/").empty(),
          "only https, and no name before the host");
    Check(std::string(kReleasesPath).find("rubiconvr") != std::string::npos && std::wstring(kUserAgent) == L"RubiconVR-Launcher", "who asks: the program's name, nothing of the player");

    install::Log* quiet = new fakes::TextLog;
    {
        FakeHttp http;
        const Found f = Look(http, *quiet, "0.1.0-rc1");
        Check(!f.ok && f.newer.empty() && !f.error.empty(), "offline: no answer, and nothing else happens");
        http.pages[kList] = "<html>";
        Check(!Look(http, *quiet, "0.1.0-rc1").ok, "an answer that is no list: no answer");
    }
    FakeHttp http;
    const Made one = Publish(http, "0.1.0-rc1"), two = Publish(http, "0.1.0-rc2");
    const auto list = [&](const std::string& digest, size_t size) {
        return "[" + Entry("v0.1.0-rc3", "a draft", {Asset("RubiconVR-v0.1.0-rc3.zip", 5, ""), Asset(kSumsFile, 5, "")}, true) + "," +
               Entry("v0.1.0-rc2", "## New\\r\\n- **Reload** by [hand](https://x)\\r\\n", {Asset("RubiconVR-v0.1.0-rc2.zip", size, digest), Asset(kSumsFile, 90, "")}) + "," +
               Entry("v0.0.9", "no files", {}) + "," +
               Entry("v0.1.0-rc1", "first", {Asset("RubiconVR-v0.1.0-rc1.zip", one.zip.size(), one.sha), Asset(kSumsFile, 90, "")}) + "]";
    };
    http.pages[kList] = list(two.sha, two.zip.size());
    const Found f = Look(http, *quiet, "0.1.0-rc1");
    Check(f.ok && f.newer.size() == 1 && f.newer[0].tag == "v0.1.0-rc2", "rc1 finds rc2, not the draft, not the older one");
    Check(f.hasSame && f.same.tag == "v0.1.0-rc1", "and its own release, for Repair");
    Check(Look(http, *quiet, "0.1.0-rc2").newer.empty() && Look(http, *quiet, "0.1.0").newer.empty(), "the newest finds nothing newer, the final one no candidate");
    const auto notes = NoteLines(f.newer[0].notes, 10);
    Check(notes.size() == 2 && notes[0] == "New" && notes[1] == "- Reload by hand", "what is new, as plain lines");
    {
        const Download d = Fetch(http, *quiet, f.newer[0]);
        Check(d.ok && d.package.list.version == "0.1.0-rc2", "the download is whole, checked and opened");
        bool asIs = true;
        for (const std::string& a : http.asked) asIs = asIs && a.find("evil") == std::string::npos;
        Check(asIs, "the address in the answer is never used");
        Check(!Fetch(http, *quiet, f.newer[0], [](void*, size_t, size_t) { return false; }).ok, "a download can be stopped");
    }
    {
        http.pages[kList] = list(std::string(64, 'a'), two.zip.size());
        Check(!Fetch(http, *quiet, Look(http, *quiet, "0.1.0-rc1").newer[0]).ok, "GitHub's own hash says otherwise: refused");
        http.pages[kList] = list("", two.zip.size());
        Check(Fetch(http, *quiet, Look(http, *quiet, "0.1.0-rc1").newer[0]).ok, "no hash of GitHub's own: the release's list is enough");
        http.pages[kList] = list("", two.zip.size() + 1);
        Check(!Fetch(http, *quiet, Look(http, *quiet, "0.1.0-rc1").newer[0]).ok, "another size: refused");
        http.pages[kList] = list("", two.zip.size());
        const Release r = Look(http, *quiet, "0.1.0-rc1").newer[0];
        const std::string folder = std::string(kDownloadHost) + kDownloadPath + "v0.1.0-rc2/";
        http.pages[folder + "RubiconVR-v0.1.0-rc2.zip"][40] ^= 1;
        const Download changed = Fetch(http, *quiet, r);
        Check(!changed.ok && changed.error.find("SHA-256") != std::string::npos, "one bit changed on the way: refused, and the log says why");
        http.pages[folder + kSumsFile] = "nothing";
        Check(!Fetch(http, *quiet, r).ok, "no hash in the release's list: refused");
    }
    // From rc1 to rc2 through the made-up GitHub, on files in memory.
    {
        FakeHttp web;
        const Made next = Publish(web, "0.1.0-rc2");
        web.pages[kList] = "[" + Entry("v0.1.0-rc2", "x", {Asset("RubiconVR-v0.1.0-rc2.zip", next.zip.size(), next.sha), Asset(kSumsFile, 90, "")}) + "]";
        fakes::FakeFiles fs;
        const std::wstring dir = L"C:\\Mod\\";
        for (const auto& [name, data] : fakes::Release("0.1.0-rc1")) fs.Put(dir + install::WidenAscii(name), data);
        const Found found = Look(web, *quiet, install::Verify(fs, dir).version);
        const Download d = Fetch(web, *quiet, found.newer.at(0));
        Check(install::Place(fs, *quiet, d.package, dir, L"20261224-120000").ok && install::Verify(fs, dir).version == "0.1.0-rc2" && install::Verify(fs, dir).Bad().empty(),
              "rc1 looks, downloads and becomes rc2");
    }
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
