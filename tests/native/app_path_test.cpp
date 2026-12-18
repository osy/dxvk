/*
 * dxvk_set_executable_path: the directx-native name of the program whose
 * workload the process hosts.
 *
 * Build:
 *   g++ -std=c++17 -O1 -o app_path_test tests/native/app_path_test.cpp -ldl
 * Run:
 *   LD_LIBRARY_PATH=build/src/dxgi ./app_path_test build/src/d3d11/libdxvk_d3d11.so
 *
 * A bare file name is given a backslash, so the per-application profiles
 * (matched as a Windows path's last component) see it; a Windows path is
 * kept; NULL and "" restore dxvk's own notion.  Every check prints a PASS
 * or FAIL line; the exit status is the number of failures.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

#include <dlfcn.h>

typedef int32_t (*PFN_set)(const char* path);

static int g_failures = 0;

static void check(bool ok, const char* name) {
  if (!ok)
    g_failures++;
  printf("%s %s\n", ok ? "PASS" : "FAIL", name);
}

static bool env_is(const char* want) {
  const char* v = getenv("DXVK_APP_PATH");
  return want ? (v && !strcmp(v, want)) : !v;
}

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "libdxvk_d3d11.so.0";
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  auto set = lib ? reinterpret_cast<PFN_set>(dlsym(lib, "dxvk_set_executable_path")) : nullptr;
  check(set != nullptr, "dxvk_set_executable_path exported");
  if (!set)
    return g_failures;

  check(set("Cyberpunk2077.exe") == 0 && env_is("\\Cyberpunk2077.exe"),
        "a bare file name is given a backslash");
  check(set("C:\\Games\\x.exe") == 0 && env_is("C:\\Games\\x.exe"),
        "a Windows path is kept");
  check(set("") == 0 && env_is(nullptr), "an empty name restores dxvk's own");
  check(set("y.exe") == 0 && set(nullptr) == 0 && env_is(nullptr),
        "NULL restores dxvk's own");

  printf("%d failure(s)\n", g_failures);
  return g_failures;
}
