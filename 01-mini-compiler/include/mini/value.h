#pragma once

#include <string>
#include <variant>

namespace mini {

// Nil 类型：函数无返回值、nil 字面量
struct Nil {};

// 运行期值：Number(double) / Bool / String / Nil
using Value = std::variant<Nil, bool, double, std::string>;

inline Value makeNil() { return Nil{}; }
inline Value makeBool(bool v) { return v; }
inline Value makeNumber(double v) { return v; }
inline Value makeString(std::string v) { return v; }

bool isNil(const Value& v);
bool isBool(const Value& v);
bool isNumber(const Value& v);
bool isString(const Value& v);

// 同类型按值比较；不同类型视为不相等
bool valuesEqual(const Value& a, const Value& b);

// 运行时错误提示用的类型名：nil / bool / number / string
const char* typeName(const Value& v);

// print 输出格式：见需求设计文档 3.3
std::string toString(const Value& v);

}  // namespace mini
