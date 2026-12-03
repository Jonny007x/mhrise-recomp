// nsp_import.h — NSP/extracted-NCA → deployment structure (exefs/, romfs/, aoc/<tid>).
// C++ port of tools/import_nsp.py (§2-§9), the byte-verified reference implementation.
// All formulas trace to hactool sources (nca.c/bktr.h/romfs.h/nso.h) or to measured
// anchors on JP 16.0.1 data — see the Python file for the full citation trail.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace nsp {

// inputs: NSP files, bare .nca files (base program), and bare .tik files (filename or
// ticket content at 0x2A0 gives the rightsId). Output follows the rutas.txt layout.
// test_mode: files > 16 MiB only have their head decrypted and verified (no 20 GB writes).
bool import_nsp(const std::string& keys_path, const std::string& out_dir,
                const std::vector<std::string>& inputs, bool test_mode,
                const std::function<void(const std::string&)>& log, std::string& err);

// JP 16.0.1 main build ID, measured from the NSO header (0x40-0x53). WW uses
// 55d50ca1... — do not mix them (docs/JP-1601-guide.md).
constexpr const char* kJp1601BuildId = "92df51d37268a38cb6ddb55d01aca7c02ae5a587";

}  // namespace nsp
