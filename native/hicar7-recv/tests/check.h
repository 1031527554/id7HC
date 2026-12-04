// SPDX-License-Identifier: GPL-3.0-only
// 极简测试框架：不引入第三方依赖（车机工具链要尽量简单，见 docs/target-build.md）。
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace check {

struct Case {
  const char* name;
  std::function<void()> fn;
};

inline std::vector<Case>& registry() {
  static std::vector<Case> r;
  return r;
}
inline int& failures() {
  static int f = 0;
  return f;
}
inline int& checks() {
  static int c = 0;
  return c;
}

struct Registrar {
  Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

inline int run_all() {
  for (auto& c : registry()) {
    const int before = failures();
    std::printf("[ RUN  ] %s\n", c.name);
    try {
      c.fn();
    } catch (const std::exception& e) {
      ++failures();
      std::fprintf(stderr, "FAIL %s: unexpected exception: %s\n", c.name, e.what());
    }
    if (failures() == before) {
      std::printf("[  OK  ] %s\n", c.name);
    } else {
      std::printf("[ FAIL ] %s\n", c.name);
    }
  }
  std::printf("\n%d checks, %d failures, %zu cases\n", checks(), failures(), registry().size());
  return failures() == 0 ? 0 : 1;
}

} // namespace check

#define HICAR7_TEST(name)                                                       \
  static void name();                                                           \
  static ::check::Registrar hicar7_reg_##name(#name, name);                      \
  static void name()

#define CHECK_TRUE(cond)                                                        \
  do {                                                                          \
    ++::check::checks();                                                        \
    if (!(cond)) {                                                              \
      ++::check::failures();                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                           \
  } while (0)

#define CHECK_EQ(a, b)                                                          \
  do {                                                                          \
    ++::check::checks();                                                        \
    const auto& hicar7_a = (a);                                                 \
    const auto& hicar7_b = (b);                                                 \
    if (!(hicar7_a == hicar7_b)) {                                              \
      ++::check::failures();                                                    \
      std::fprintf(stderr, "FAIL %s:%d  %s == %s\n", __FILE__, __LINE__, #a,    \
                   #b);                                                         \
    }                                                                           \
  } while (0)

#define CHECK_THROWS(ex_type, expr)                                             \
  do {                                                                          \
    ++::check::checks();                                                        \
    bool hicar7_threw = false;                                                  \
    try {                                                                       \
      (void)(expr);                                                             \
    } catch (const ex_type&) {                                                  \
      hicar7_threw = true;                                                      \
    } catch (...) {                                                             \
    }                                                                           \
    if (!hicar7_threw) {                                                        \
      ++::check::failures();                                                    \
      std::fprintf(stderr, "FAIL %s:%d  expected %s from %s\n", __FILE__,       \
                   __LINE__, #ex_type, #expr);                                  \
    }                                                                           \
  } while (0)
