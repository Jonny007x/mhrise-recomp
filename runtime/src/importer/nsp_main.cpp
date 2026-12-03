// nsp_main.cpp — standalone test binary for the NSP importer.
// Usage: nsp_import --keys <prod.keys> --out <dir> [--test] <nsp|nca|tik ...>
// Compiled for Android arm64 with the NDK and run on-device via adb.
#include "nsp_import.h"

#include <cstdio>

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    std::string keys, out;
    bool test = false;
    std::vector<std::string> inputs;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--keys" && i + 1 < argc) keys = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--test") test = true;
        else inputs.push_back(a);
    }
    if (keys.empty() || out.empty() || inputs.empty()) {
        fprintf(stderr, "usage: %s --keys <prod.keys> --out <dir> [--test] <nsp|nca|tik ...>\n", argv[0]);
        return 2;
    }
    std::string err;
    bool ok = nsp::import_nsp(keys, out, inputs, test, [](const std::string& m) { printf("%s\n", m.c_str()); }, err);
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", err.c_str());
        return 1;
    }
    return 0;
}
