#pragma once

#include <memory>
#include <string>
#include <vector>

namespace mini {

// C 类型模型（Windows x64 / LLP64：char=1, short=2, int=4, long=4,
// long long=8, float=4, double=8, long double=8, 指针=8）。
// 标量类型的编号同时作为字节码操作数传给运行时，必须与 x64_runtime.c 中的
// CT_* 常量保持一致。
enum class CTypeKind {
  Unknown = 0,
  Void = 1,
  Bool = 2,
  Char = 3,
  SChar = 4,
  UChar = 5,
  Short = 6,
  UShort = 7,
  Int = 8,
  UInt = 9,
  Long = 10,
  ULong = 11,
  LongLong = 12,
  ULongLong = 13,
  Float = 14,
  Double = 15,
  LongDouble = 16,
  Enum = 17,
  Pointer = 18,
  Array = 19,
  Struct = 20
};

struct CRecord;

struct CType {
  CTypeKind kind = CTypeKind::Unknown;
  std::shared_ptr<CType> pointee;              // Pointer
  std::shared_ptr<CType> element;              // Array
  int arrayLen = 0;                            // Array 元素个数，0 表示不完整数组
  std::shared_ptr<CRecord> record;             // Struct
};

struct CField {
  std::string name;
  CType type;
  int offset = 0;
};

struct CRecord {
  std::string tag;
  std::vector<CField> fields;
  int size = 0;
  int align = 1;
  bool complete = false;
};

inline CType makeCType(CTypeKind k) {
  CType t;
  t.kind = k;
  return t;
}

inline CType makePointerType(const CType& to) {
  CType t;
  t.kind = CTypeKind::Pointer;
  t.pointee = std::make_shared<CType>(to);
  return t;
}

inline CType makeArrayType(const CType& elem, int len) {
  CType t;
  t.kind = CTypeKind::Array;
  t.element = std::make_shared<CType>(elem);
  t.arrayLen = len;
  return t;
}

inline bool cIsInteger(CTypeKind k) {
  switch (k) {
    case CTypeKind::Bool:
    case CTypeKind::Char:
    case CTypeKind::SChar:
    case CTypeKind::UChar:
    case CTypeKind::Short:
    case CTypeKind::UShort:
    case CTypeKind::Int:
    case CTypeKind::UInt:
    case CTypeKind::Long:
    case CTypeKind::ULong:
    case CTypeKind::LongLong:
    case CTypeKind::ULongLong:
    case CTypeKind::Enum:
      return true;
    default:
      return false;
  }
}

inline bool cIsFloat(CTypeKind k) {
  return k == CTypeKind::Float || k == CTypeKind::Double ||
         k == CTypeKind::LongDouble;
}

inline bool cIsArithmetic(CTypeKind k) {
  return cIsInteger(k) || cIsFloat(k);
}

inline bool cIsPointer(CTypeKind k) { return k == CTypeKind::Pointer; }

inline bool cIsScalar(CTypeKind k) {
  return cIsArithmetic(k) || k == CTypeKind::Pointer;
}

inline bool cIsUnsigned(CTypeKind k) {
  switch (k) {
    case CTypeKind::Bool:
    case CTypeKind::UChar:
    case CTypeKind::UShort:
    case CTypeKind::UInt:
    case CTypeKind::ULong:
    case CTypeKind::ULongLong:
      return true;
    default:
      return false;
  }
}

inline int cTypeBits(CTypeKind k) {
  switch (k) {
    case CTypeKind::Bool:
      return 1;
    case CTypeKind::Char:
    case CTypeKind::SChar:
    case CTypeKind::UChar:
      return 8;
    case CTypeKind::Short:
    case CTypeKind::UShort:
      return 16;
    case CTypeKind::Int:
    case CTypeKind::UInt:
    case CTypeKind::Long:
    case CTypeKind::ULong:
    case CTypeKind::Enum:
      return 32;
    case CTypeKind::LongLong:
    case CTypeKind::ULongLong:
      return 64;
    case CTypeKind::Float:
      return 32;
    case CTypeKind::Double:
    case CTypeKind::LongDouble:
      return 64;
    case CTypeKind::Pointer:
      return 64;
    default:
      return 0;
  }
}

inline int cTypeSize(CTypeKind k) {
  if (k == CTypeKind::Void || k == CTypeKind::Unknown) return 0;
  if (k == CTypeKind::Array || k == CTypeKind::Struct) return 0;
  const int bits = cTypeBits(k);
  if (bits <= 0) return 0;
  return bits < 8 ? 1 : bits / 8;
}

inline int cTypeRank(CTypeKind k) {
  switch (k) {
    case CTypeKind::Int:
    case CTypeKind::UInt:
      return 1;
    case CTypeKind::Long:
    case CTypeKind::ULong:
      return 2;
    case CTypeKind::LongLong:
    case CTypeKind::ULongLong:
      return 3;
    default:
      return 0;
  }
}

inline CTypeKind cUnsignedCounterpart(CTypeKind k) {
  switch (k) {
    case CTypeKind::Int:
      return CTypeKind::UInt;
    case CTypeKind::Long:
      return CTypeKind::ULong;
    case CTypeKind::LongLong:
      return CTypeKind::ULongLong;
    case CTypeKind::UInt:
    case CTypeKind::ULong:
    case CTypeKind::ULongLong:
      return k;
    default:
      return k;
  }
}

// C 的整数提升：bool/char/short/enum 全部提升为 int
inline CTypeKind cPromote(CTypeKind k) {
  switch (k) {
    case CTypeKind::Bool:
    case CTypeKind::Char:
    case CTypeKind::SChar:
    case CTypeKind::UChar:
    case CTypeKind::Short:
    case CTypeKind::UShort:
    case CTypeKind::Enum:
      return CTypeKind::Int;
    default:
      return k;
  }
}

// C 的 usual arithmetic conversions
inline CTypeKind cUsualArithmetic(CTypeKind a, CTypeKind b) {
  if (a == CTypeKind::Unknown || b == CTypeKind::Unknown) {
    return CTypeKind::Unknown;
  }
  if (!cIsArithmetic(a) || !cIsArithmetic(b)) return CTypeKind::Unknown;
  if (a == CTypeKind::LongDouble || b == CTypeKind::LongDouble) {
    return CTypeKind::LongDouble;
  }
  if (a == CTypeKind::Double || b == CTypeKind::Double) {
    return CTypeKind::Double;
  }
  if (a == CTypeKind::Float || b == CTypeKind::Float) {
    return CTypeKind::Float;
  }
  a = cPromote(a);
  b = cPromote(b);
  if (a == b) return a;

  const bool ua = cIsUnsigned(a);
  const bool ub = cIsUnsigned(b);
  if (ua == ub) {
    return cTypeRank(a) >= cTypeRank(b) ? a : b;
  }
  const CTypeKind u = ua ? a : b;
  const CTypeKind s = ua ? b : a;
  // 有符号类型能表示无符号类型的全部值时，转换为有符号类型
  if (cTypeBits(s) > cTypeBits(u)) return s;
  return cUnsignedCounterpart(s);
}

inline const char* cTypeName(CTypeKind k) {
  switch (k) {
    case CTypeKind::Void: return "void";
    case CTypeKind::Bool: return "bool";
    case CTypeKind::Char: return "char";
    case CTypeKind::SChar: return "signed char";
    case CTypeKind::UChar: return "unsigned char";
    case CTypeKind::Short: return "short";
    case CTypeKind::UShort: return "unsigned short";
    case CTypeKind::Int: return "int";
    case CTypeKind::UInt: return "unsigned int";
    case CTypeKind::Long: return "long";
    case CTypeKind::ULong: return "unsigned long";
    case CTypeKind::LongLong: return "long long";
    case CTypeKind::ULongLong: return "unsigned long long";
    case CTypeKind::Float: return "float";
    case CTypeKind::Double: return "double";
    case CTypeKind::LongDouble: return "long double";
    case CTypeKind::Enum: return "enum";
    case CTypeKind::Pointer: return "pointer";
    case CTypeKind::Array: return "array";
    case CTypeKind::Struct: return "struct";
    default: return "unknown";
  }
}

// ---------- 完整类型（指针/数组/结构体）布局与兼容性 ----------

inline int cAlignOf(const CType& t) {
  switch (t.kind) {
    case CTypeKind::Bool:
    case CTypeKind::Char:
    case CTypeKind::SChar:
    case CTypeKind::UChar:
      return 1;
    case CTypeKind::Short:
    case CTypeKind::UShort:
      return 2;
    case CTypeKind::Int:
    case CTypeKind::UInt:
    case CTypeKind::Long:
    case CTypeKind::ULong:
    case CTypeKind::Float:
    case CTypeKind::Enum:
      return 4;
    case CTypeKind::LongLong:
    case CTypeKind::ULongLong:
    case CTypeKind::Double:
    case CTypeKind::LongDouble:
    case CTypeKind::Pointer:
      return 8;
    case CTypeKind::Array:
      return t.element ? cAlignOf(*t.element) : 1;
    case CTypeKind::Struct:
      return (t.record && t.record->align > 0) ? t.record->align : 1;
    default:
      return 1;
  }
}

inline int cSizeOf(const CType& t) {
  switch (t.kind) {
    case CTypeKind::Array:
      if (!t.element) return 0;
      return cSizeOf(*t.element) * t.arrayLen;
    case CTypeKind::Struct:
      return t.record ? t.record->size : 0;
    case CTypeKind::Unknown:
    case CTypeKind::Void:
      return 0;
    default:
      return cTypeSize(t.kind);
  }
}

inline CType cDecayType(const CType& t) {
  if (t.kind == CTypeKind::Array && t.element) {
    return makePointerType(*t.element);
  }
  return t;
}

inline bool cSameType(const CType& a, const CType& b) {
  if (a.kind == CTypeKind::Unknown || b.kind == CTypeKind::Unknown) return true;
  if (a.kind != b.kind) return false;
  switch (a.kind) {
    case CTypeKind::Pointer:
      if (!a.pointee || !b.pointee) return true;
      return cSameType(*a.pointee, *b.pointee);
    case CTypeKind::Array:
      if (a.arrayLen != b.arrayLen) return false;
      if (!a.element || !b.element) return true;
      return cSameType(*a.element, *b.element);
    case CTypeKind::Struct:
      return a.record == b.record;
    default:
      return true;
  }
}

inline bool cIsVoidPointer(const CType& t) {
  return t.kind == CTypeKind::Pointer && t.pointee &&
         t.pointee->kind == CTypeKind::Void;
}

inline bool cIsCharType(const CType& t) {
  return t.kind == CTypeKind::Char || t.kind == CTypeKind::SChar ||
         t.kind == CTypeKind::UChar;
}

inline bool cIsCharPointer(const CType& t) {
  return t.kind == CTypeKind::Pointer && t.pointee && cIsCharType(*t.pointee);
}

inline bool cIsAggregate(const CType& t) {
  return t.kind == CTypeKind::Array || t.kind == CTypeKind::Struct;
}

inline bool cConvertible(CTypeKind from, CTypeKind to) {
  if (from == CTypeKind::Unknown || to == CTypeKind::Unknown) return true;
  if (to == CTypeKind::Void) return true;
  if (cIsArithmetic(from) && cIsArithmetic(to)) return true;
  if (from == CTypeKind::Pointer && to == CTypeKind::Pointer) return true;
  if (from == CTypeKind::Pointer && cIsInteger(to)) return true;
  if (cIsInteger(from) && to == CTypeKind::Pointer) return true;
  return false;
}

}  // namespace mini
