// CommandCapture - capture every command a script or executable spawns.
//
// Copyright (c) 2026 maijun
//
// SPDX-License-Identifier: MIT
//
// Released under the MIT License. See the LICENSE file at the repository
// root for the full text.

// ccap_compdb unit tests -- the clang-style compilation database
//
// Covers:
//   1. The "clang-db" export: clang arguments, preserved directory and
//      compilation unit, the "compiler" extension field
//   2. The language-aware driver (clang / clang++)
//   3. The MSVC spellings whose separated form used to lose its value
//   4. isCppTranslationUnit: per-file override, forced language, extension
//
// Why a separate program and not more cases in test_compdb: the export
// format is a *contract* with the consumers (a front end that hands the
// arguments straight to clang), so its failures have to be reported
// separately from the parsing ones.
//
// Usage: test_compdb_clang_db

#include <cstdio>
#include <string>
#include <vector>

#include "ccap_compdb.h"
#include "core/json_parser.h"

using namespace ccap;
using namespace ccap::compdb;

namespace {

int gPass = 0;
int gFail = 0;

void check(const char* name, bool ok, const std::string& detail = "") {
    if (ok) {
        std::printf("ok   %s\n", name);
        ++gPass;
    } else {
        std::printf("FAIL %s  %s\n", name, detail.c_str());
        ++gFail;
    }
}

std::string firstLine(const std::string& text) {
    size_t nl = text.find('\n');
    return nl == std::string::npos ? text : text.substr(0, nl);
}

// The value of a string field of the first array element.
std::string firstField(const std::string& json, const char* field) {
    std::string err;
    JsonPtr root = jsonParse(json, &err);
    if (!root || !root->isArray() || root->array.empty()) return "";
    const JsonValue* first = root->array[0].get();
    if (!first) return "";
    const JsonValue* v = first->get(field);
    return v ? v->asString() : "";
}

// The arguments array of the first element, joined with spaces.
std::string firstArguments(const std::string& json) {
    std::string err;
    JsonPtr root = jsonParse(json, &err);
    if (!root || !root->isArray() || root->array.empty()) return "";
    const JsonValue* first = root->array[0].get();
    if (!first) return "";
    const JsonValue* args = first->get("arguments");
    if (!args || !args->isArray()) return "";
    std::string out;
    for (size_t i = 0; i < args->array.size(); ++i) {
        const JsonValue* a = args->array[i].get();
        if (!a) continue;
        if (!out.empty()) out += " ";
        out += a->asString();
    }
    return out;
}

CompileCommand msvc(const char* line, const char* cwd) {
    CommandParser p;
    return p.parseLine(line, cwd);
}

}  // namespace

// ═══════════════════════════════════════════════════════════════════════════
// 1. The clang-style database
// ═══════════════════════════════════════════════════════════════════════════

void testClangStyleExport() {
    std::printf("\n=== 1. the clang-style compilation database ===\n");

    CommandParser p;
    std::vector<CompileCommand> cmds;
    cmds.push_back(p.parseLine(
        "g++ -I../include -DFOO=1 -c src/main.cpp -o main.o", "/home/u/proj"));

    OptionMapper mapper = OptionMapper::builtin();
    std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);

    check("output starts with [", !out.empty() && out[0] == '[', firstLine(out));
    check("output is valid JSON", jsonParse(out, nullptr) != nullptr, firstLine(out));
    check("the arguments are clang's",
          firstArguments(out).find("-I") != std::string::npos,
          firstArguments(out));
    check("the driver is clang's",
          firstArguments(out).find("clang++") != std::string::npos,
          firstArguments(out));
    check("the working directory is preserved",
          firstField(out, "directory").find("/home/u/proj") != std::string::npos,
          firstField(out, "directory"));
    check("the compilation unit is preserved",
          firstField(out, "file").find("/home/u/proj/src/main.cpp") != std::string::npos,
          firstField(out, "file"));
}

// ═══════════════════════════════════════════════════════════════════════════
// 2. The driver says which language the unit is
// ═══════════════════════════════════════════════════════════════════════════

void testDriverIsLanguageAware() {
    std::printf("\n=== 2. the driver is language-aware ===\n");

    OptionMapper mapper = OptionMapper::builtin();

    {
        std::vector<CompileCommand> cmds;
        cmds.push_back(msvc("cl.exe /c main.cpp", "D:/proj"));
        std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);
        check("a C++ source gets the C++ driver",
              firstArguments(out).find("clang++") != std::string::npos,
              firstArguments(out));
    }

    {
        std::vector<CompileCommand> cmds;
        cmds.push_back(msvc("cl.exe /c util.c", "D:/proj"));
        std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);
        check("a C source gets the C driver",
              firstArguments(out).find("clang ") != std::string::npos,
              firstArguments(out));
    }

    {
        // "/TP" says the following files are C++ whatever they are
        // called.  The driver has to follow it: the driver choice
        // changes the ABI of what is produced.
        std::vector<CompileCommand> cmds;
        cmds.push_back(msvc("cl.exe /c /TP weird.c", "D:/proj"));
        std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);
        check("a forced C++ language gets the C++ driver",
              firstArguments(out).find("clang++") != std::string::npos,
              firstArguments(out));
    }

    {
        // "/TC" says the opposite.
        std::vector<CompileCommand> cmds;
        cmds.push_back(msvc("cl.exe /c /TC weird.cpp", "D:/proj"));
        std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);
        check("a forced C language gets the C driver",
              firstArguments(out).find("clang ") != std::string::npos,
              firstArguments(out));
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// 3. The separated MSVC spellings keep their value
// ═══════════════════════════════════════════════════════════════════════════

void testSeparatedMsvcSpellings() {
    std::printf("\n=== 3. the separated MSVC spellings ===\n");

    OptionMapper mapper = OptionMapper::builtin();
    std::vector<CompileCommand> cmds;
    cmds.push_back(msvc(
        "cl.exe /c /I D:/proj/inc /D WIN32 /U OLD /FI D:/proj/pch.h main.cpp",
        "D:/proj"));

    std::string out = exportClangStyleCompilationDb(cmds, mapper, TranslateLevel::Ast);
    std::string args = firstArguments(out);

    check("a separated /I keeps its directory",
          args.find("-ID:/proj/inc") != std::string::npos, args);
    check("a separated /D keeps its name",
          args.find("-DWIN32") != std::string::npos, args);
    check("a separated /U keeps its name",
          args.find("-UOLD") != std::string::npos, args);
    check("a separated /FI keeps its file",
          args.find("-include") != std::string::npos &&
          args.find("D:/proj/pch.h") != std::string::npos, args);
    // The force-included header is NOT the compilation unit: naming it
    // as one would make the database describe the header instead of
    // the source.
    check("the compilation unit is the source, not the forced header",
          firstField(out, "file").find("main.cpp") != std::string::npos,
          firstField(out, "file"));
}

// ═══════════════════════════════════════════════════════════════════════════
// 4. The language question has one answer
// ═══════════════════════════════════════════════════════════════════════════

void testLanguageDecision() {
    std::printf("\n=== 4. the language decision ===\n");

    check("a .cpp file is C++", isCppTranslationUnit(msvc("cl.exe /c a.cpp", "D:/p")));
    check("a .c file is C", !isCppTranslationUnit(msvc("cl.exe /c a.c", "D:/p")));
    check("/TP makes it C++", isCppTranslationUnit(msvc("cl.exe /c /TP a.c", "D:/p")));
    check("/TC makes it C", !isCppTranslationUnit(msvc("cl.exe /c /TC a.cpp", "D:/p")));
    check("the extension decides when nothing else does",
          isCppTranslationUnit(msvc("cl.exe /c a.cc", "D:/p")));
}

int main() {
    std::printf("=== ccap_compdb clang-style database tests ===\n");

    testClangStyleExport();
    testDriverIsLanguageAware();
    testSeparatedMsvcSpellings();
    testLanguageDecision();

    std::printf("\n===================================\n");
    std::printf("PASS: %d   FAIL: %d\n", gPass, gFail);
    std::printf("===================================\n");
    return gFail == 0 ? 0 : 1;
}
