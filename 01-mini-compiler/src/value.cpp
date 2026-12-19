#include "mini/value.h"

#include <cmath>
#include <iomanip>
#include <sstream>
#include <type_traits>

namespace mini {

bool isNil(const Value& v) { return std::holds_alternative<Nil>(v); }
bool isBool(const Value& v) { return std::holds_alternative<bool>(v); }
bool isNumber(const Value& v) { return std::holds_alternative<double>(v); }
bool isString(const Value& v) { return std::holds_alternative<std::string>(v); }

bool valuesEqual(const Value& a, const Value& b) {
  if (a.index() != b.index()) return false;
  return std::visit(
      [&b](const auto& lhs) -> bool {
        using T = std::decay_t<decltype(lhs)>;
        if constexpr (std::is_same_v<T, Nil>) {
          return true;
        } else {
          return lhs == std::get<T>(b);
        }
      },
      a);
}

const char* typeName(const Value& v) {
  return std::visit(
      [](const auto& x) -> const char* {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, Nil>) {
          return "nil";
        } else if constexpr (std::is_same_v<T, bool>) {
          return "bool";
        } else if constexpr (std::is_same_v<T, double>) {
          return "number";
        } else {
          return "string";
        }
      },
      v);
}

std::string toString(const Value& v) {
  if (const auto* n = std::get_if<double>(&v)) {
    std::ostringstream out;
    const double value = *n;
    // 安全范围内的整数按整数输出，避免 3628800 被格式化为 3.6288e+06
    if (std::isfinite(value) && std::trunc(value) == value &&
        std::fabs(value) < 1e15) {
      out << std::fixed << std::setprecision(0) << value;
    } else {
      out << value;
    }
    return out.str();
  }
  if (const auto* b = std::get_if<bool>(&v)) return *b ? "true" : "false";
  if (const auto* s = std::get_if<std::string>(&v)) return *s;
  return "nil";
}

}  // namespace mini
