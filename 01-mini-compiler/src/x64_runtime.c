/* 01-mini-compiler x64 后端运行时（C ABI，Windows x64 调用约定）
 * 值的 64 位 NaN-boxing 编码与 x64_codegen.cpp 保持一致。
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include <ctype.h>

#define VM_NIL   0x7FF8000000000000ULL
#define VM_FALSE 0x7FF8000000000001ULL
#define VM_TRUE  0x7FF8000000000002ULL
#define VM_STR_TAG 0x7FF9000000000000ULL
#define VM_TAG_MASK 0x7FF8000000000000ULL

typedef union {
  double d;
  uint64_t u;
} DoubleBits;

static int is_boxed(uint64_t v) {
  return (v & VM_TAG_MASK) == VM_TAG_MASK;
}

static int is_string(uint64_t v) {
  return (v >> 48) == (VM_STR_TAG >> 48);
}

static double as_number(uint64_t v, uint32_t line, uint32_t col,
                        const char *msg) {
  if (is_boxed(v)) {
    fprintf(stderr, "runtime error at %u:%u: %s\n", line, col, msg);
    exit(2);
  }
  DoubleBits db;
  db.u = v;
  return db.d;
}

static uint64_t box_number(double d) {
  DoubleBits db;
  db.d = d;
  return db.u;
}

static uint64_t box_bool(int b) {
  return b ? VM_TRUE : VM_FALSE;
}

static char *as_string(uint64_t v, uint32_t line, uint32_t col,
                       const char *msg) {
  if (!is_string(v)) {
    fprintf(stderr, "runtime error at %u:%u: %s\n", line, col, msg);
    exit(2);
  }
  uintptr_t ptr = (uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);
  return (char *)ptr;
}

static char *dup_string(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = (char *)malloc(n);
  if (!p) {
    fprintf(stderr, "runtime error: out of memory\n");
    exit(2);
  }
  memcpy(p, s, n);
  return p;
}

static uint64_t box_string_ptr(char *p) {
  return VM_STR_TAG | ((uint64_t)(uintptr_t)p & 0x0000FFFFFFFFFFFFULL);
}

uint64_t mini_rt_str_lit(const char *s) {
  return box_string_ptr(dup_string(s));
}

void mini_rt_bool_error(uint32_t line, uint32_t col) {
  fprintf(stderr, "runtime error at %u:%u: condition must be bool\n", line, col);
  exit(2);
}

void mini_rt_bad_call(uint32_t line, uint32_t col) {
  fprintf(stderr, "runtime error at %u:%u: call to unknown function\n", line, col);
  exit(2);
}

uint64_t mini_rt_add(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  if (!is_boxed(a) && !is_boxed(b)) {
    DoubleBits da, db;
    da.u = a;
    db.u = b;
    return box_number(da.d + db.d);
  }
  if (is_string(a) && is_string(b)) {
    char *sa = as_string(a, line, col, "invalid string");
    char *sb = as_string(b, line, col, "invalid string");
    size_t la = strlen(sa);
    size_t lb = strlen(sb);
    char *out = (char *)malloc(la + lb + 1);
    if (!out) {
      fprintf(stderr, "runtime error: out of memory\n");
      exit(2);
    }
    memcpy(out, sa, la);
    memcpy(out + la, sb, lb + 1);
    return box_string_ptr(out);
  }
  fprintf(stderr, "runtime error at %u:%u: '+' requires two numbers or two strings\n",
          line, col);
  exit(2);
}

uint64_t mini_rt_sub(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  return box_number(as_number(a, line, col, "arithmetic requires numbers") -
                    as_number(b, line, col, "arithmetic requires numbers"));
}

uint64_t mini_rt_mul(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  return box_number(as_number(a, line, col, "arithmetic requires numbers") *
                    as_number(b, line, col, "arithmetic requires numbers"));
}

uint64_t mini_rt_div(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "arithmetic requires numbers");
  double rhs = as_number(b, line, col, "arithmetic requires numbers");
  if (rhs == 0.0) {
    fprintf(stderr, "runtime error at %u:%u: division by zero\n", line, col);
    exit(2);
  }
  return box_number(lhs / rhs);
}

uint64_t mini_rt_mod(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "arithmetic requires numbers");
  double rhs = as_number(b, line, col, "arithmetic requires numbers");
  if (rhs == 0.0) {
    fprintf(stderr, "runtime error at %u:%u: division by zero\n", line, col);
    exit(2);
  }
  return box_number(fmod(lhs, rhs));
}

uint64_t mini_rt_neg(uint64_t a, uint32_t line, uint32_t col) {
  return box_number(-as_number(a, line, col, "unary '-' requires number"));
}

uint64_t mini_rt_not(uint64_t a, uint32_t line, uint32_t col) {
  if (a == VM_TRUE) return VM_FALSE;
  if (a == VM_FALSE) return VM_TRUE;
  fprintf(stderr, "runtime error at %u:%u: '!' requires bool\n", line, col);
  exit(2);
}

static int32_t to_int32(uint64_t v, uint32_t line, uint32_t col) {
  double d = as_number(v, line, col, "bitwise op requires number");
  double t = trunc(d);
  if (!isfinite(t) || t < -2147483648.0 || t > 2147483647.0) {
    fprintf(stderr, "runtime error at %u:%u: bitwise operand out of int32 range\n",
            line, col);
    exit(2);
  }
  return (int32_t)t;
}

uint64_t mini_rt_bitnot(uint64_t a, uint32_t line, uint32_t col) {
  int32_t x = to_int32(a, line, col);
  return box_number((double)(int32_t)(~x));
}

uint64_t mini_rt_equal(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  (void)line;
  (void)col;
  int a_num = !is_boxed(a);
  int b_num = !is_boxed(b);
  if (a_num && b_num) {
    DoubleBits da, db;
    da.u = a;
    db.u = b;
    return box_bool(da.d == db.d);
  }
  if (is_string(a) && is_string(b)) {
    char *sa = as_string(a, line, col, "invalid string");
    char *sb = as_string(b, line, col, "invalid string");
    return box_bool(strcmp(sa, sb) == 0);
  }
  return box_bool(a == b);
}

uint64_t mini_rt_greater(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "comparison requires numbers");
  double rhs = as_number(b, line, col, "comparison requires numbers");
  return box_bool(lhs > rhs);
}

uint64_t mini_rt_greater_equal(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "comparison requires numbers");
  double rhs = as_number(b, line, col, "comparison requires numbers");
  return box_bool(lhs >= rhs);
}

uint64_t mini_rt_less(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "comparison requires numbers");
  double rhs = as_number(b, line, col, "comparison requires numbers");
  return box_bool(lhs < rhs);
}

uint64_t mini_rt_less_equal(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  double lhs = as_number(a, line, col, "comparison requires numbers");
  double rhs = as_number(b, line, col, "comparison requires numbers");
  return box_bool(lhs <= rhs);
}

uint64_t mini_rt_bitand(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  return box_number((double)(to_int32(a, line, col) & to_int32(b, line, col)));
}

uint64_t mini_rt_bitor(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  return box_number((double)(to_int32(a, line, col) | to_int32(b, line, col)));
}

uint64_t mini_rt_bitxor(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  return box_number((double)(to_int32(a, line, col) ^ to_int32(b, line, col)));
}

uint64_t mini_rt_shl(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  int32_t lhs = to_int32(a, line, col);
  int32_t rhs = to_int32(b, line, col);
  uint32_t count = (uint32_t)rhs & 31u;
  return box_number((double)(int32_t)((uint32_t)lhs << count));
}

uint64_t mini_rt_shr(uint64_t a, uint64_t b, uint32_t line, uint32_t col) {
  int32_t lhs = to_int32(a, line, col);
  int32_t rhs = to_int32(b, line, col);
  uint32_t count = (uint32_t)rhs & 31u;
  int32_t result;
  if (lhs >= 0) {
    result = (int32_t)((uint32_t)lhs >> count);
  } else {
    result = ~((~lhs) >> count);
  }
  return box_number((double)result);
}

typedef struct {
  char *data;
  size_t len;
  size_t cap;
} MiniStrBuf;

static void sb_reserve(MiniStrBuf *b, size_t extra) {
  if (b->len + extra + 1 <= b->cap) return;
  size_t cap = b->cap ? b->cap : 128;
  while (cap < b->len + extra + 1) cap *= 2;
  char *p = (char *)realloc(b->data, cap);
  if (!p) {
    fprintf(stderr, "runtime error: out of memory\n");
    exit(2);
  }
  b->data = p;
  b->cap = cap;
}

static void sb_append_n(MiniStrBuf *b, const char *s, size_t n) {
  sb_reserve(b, n);
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = '\0';
}

static void sb_append_c(MiniStrBuf *b, char c) { sb_append_n(b, &c, 1); }

static void sb_append_fmt(MiniStrBuf *b, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  va_list ap2;
  va_copy(ap2, ap);
  int needed = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  if (needed < 0) {
    va_end(ap2);
    return;
  }
  sb_reserve(b, (size_t)needed);
  vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
  va_end(ap2);
  b->len += (size_t)needed;
}

static double printf_number(uint64_t v, const char *msg) {
  if (v == VM_TRUE) return 1.0;
  if (v == VM_FALSE) return 0.0;
  if (is_boxed(v)) {
    fprintf(stderr, "runtime error: %s\n", msg);
    exit(2);
  }
  DoubleBits db;
  db.u = v;
  return db.d;
}

void mini_rt_printf(uint64_t fmtVal, const uint64_t *args, uint32_t argc,
                    uint32_t isC) {
  const char *fmt = NULL;
  if (isC) {
    fmt = (const char *)(uintptr_t)fmtVal;
    if (!fmt) {
      fprintf(stderr, "runtime error: printf null format pointer\n");
      exit(2);
    }
  } else {
    if (!is_string(fmtVal)) {
      fprintf(stderr, "runtime error: printf format must be string\n");
      exit(2);
    }
    fmt = as_string(fmtVal, 0, 0, "invalid format string");
  }
  MiniStrBuf out;
  out.data = NULL;
  out.len = 0;
  out.cap = 0;
  uint32_t argIndex = 0;
  const char *p = fmt;

  while (*p) {
    if (*p != '%') {
      sb_append_c(&out, *p++);
      continue;
    }
    if (p[1] == '%') {
      sb_append_c(&out, '%');
      p += 2;
      continue;
    }
    if (argIndex >= argc) {
      fprintf(stderr, "runtime error: printf not enough arguments\n");
      exit(2);
    }

    char flags[64];
    size_t flen = 0;
    flags[flen++] = '%';
    ++p;
    while (*p && strchr("-+ #0", *p)) {
      if (flen < 60) flags[flen++] = *p;
      ++p;
    }
    if (*p == '*') {
      fprintf(stderr, "runtime error: printf dynamic width not supported\n");
      exit(2);
    }
    while (isdigit((unsigned char)*p)) {
      if (flen < 60) flags[flen++] = *p;
      ++p;
    }
    if (*p == '.') {
      if (flen < 60) flags[flen++] = *p;
      ++p;
      if (*p == '*') {
        fprintf(stderr, "runtime error: printf dynamic precision not supported\n");
        exit(2);
      }
      while (isdigit((unsigned char)*p)) {
        if (flen < 60) flags[flen++] = *p;
        ++p;
      }
    }
    while (*p == 'h' || *p == 'l' || *p == 'j' || *p == 'z' || *p == 't' ||
           *p == 'L') {
      ++p;
    }
    if (!*p) {
      fprintf(stderr, "runtime error: incomplete printf format\n");
      exit(2);
    }
    const char conv = *p++;
    const uint64_t arg = args[argIndex++];

    char spec[80];
    size_t slen = 0;
    memcpy(spec, flags, flen);
    slen = flen;

    switch (conv) {
      case 'd':
      case 'i': {
        double d = printf_number(arg, "printf %d expects number");
        spec[slen++] = 'l';
        spec[slen++] = 'l';
        spec[slen++] = conv;
        spec[slen] = '\0';
        long long v = (long long)trunc(d);
        sb_append_fmt(&out, spec, v);
        break;
      }
      case 'u':
      case 'o':
      case 'x':
      case 'X': {
        double d = printf_number(arg, "printf integer format expects number");
        spec[slen++] = 'l';
        spec[slen++] = 'l';
        spec[slen++] = conv;
        spec[slen] = '\0';
        unsigned long long v =
            (unsigned long long)(long long)trunc(d);
        sb_append_fmt(&out, spec, v);
        break;
      }
      case 'f':
      case 'F':
      case 'e':
      case 'E':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        double d = printf_number(arg, "printf float format expects number");
        spec[slen++] = conv;
        spec[slen] = '\0';
        sb_append_fmt(&out, spec, d);
        break;
      }
      case 's': {
        const char *s = NULL;
        if (isC) {
          s = (const char *)(uintptr_t)arg;
          if (!s) s = "(null)";
        } else if (is_string(arg)) {
          s = as_string(arg, 0, 0, "invalid string");
        } else if (arg == VM_TRUE) {
          s = "true";
        } else if (arg == VM_FALSE) {
          s = "false";
        } else if (arg == VM_NIL) {
          s = "nil";
        } else {
          fprintf(stderr, "runtime error: printf %%s expects string\n");
          exit(2);
        }
        spec[slen++] = 's';
        spec[slen] = '\0';
        sb_append_fmt(&out, spec, s);
        break;
      }
      case 'p': {
        unsigned long long addr = 0;
        if (isC) {
          addr = (unsigned long long)arg;
        } else if (!is_boxed(arg)) {
          DoubleBits db;
          db.u = arg;
          addr = (unsigned long long)trunc(db.d);
        } else if (arg == VM_TRUE) {
          addr = 1;
        } else if (arg == VM_FALSE) {
          addr = 0;
        }
        spec[slen++] = 'l';
        spec[slen++] = 'l';
        spec[slen++] = 'x';
        spec[slen] = '\0';
        sb_append_n(&out, "0x", 2);
        sb_append_fmt(&out, spec, addr);
        break;
      }
      case 'c': {
        int ch = 0;
        if (arg == VM_TRUE || arg == VM_FALSE) {
          ch = arg == VM_TRUE ? 1 : 0;
        } else if (!is_boxed(arg)) {
          DoubleBits db;
          db.u = arg;
          ch = (int)trunc(db.d);
        } else if (is_string(arg)) {
          const char *s = as_string(arg, 0, 0, "invalid string");
          ch = (unsigned char)s[0];
        } else {
          fprintf(stderr, "runtime error: printf %%c expects number or string\n");
          exit(2);
        }
        spec[slen++] = 'c';
        spec[slen] = '\0';
        sb_append_fmt(&out, spec, ch);
        break;
      }
      default:
        fprintf(stderr, "runtime error: unsupported printf format %%%c\n", conv);
        exit(2);
    }
  }

  if (out.len > 0) {
    fwrite(out.data, 1, out.len, stdout);
  }
  free(out.data);
}

/* ---------- C 标量类型运行时（与 C++ VM 的 CTypeKind 枚举顺序一致） ---------- */
enum {
  CT_UNKNOWN = 0,
  CT_VOID = 1,
  CT_BOOL = 2,
  CT_CHAR = 3,
  CT_SCHAR = 4,
  CT_UCHAR = 5,
  CT_SHORT = 6,
  CT_USHORT = 7,
  CT_INT = 8,
  CT_UINT = 9,
  CT_LONG = 10,
  CT_ULONG = 11,
  CT_LONGLONG = 12,
  CT_ULONGLONG = 13,
  CT_FLOAT = 14,
  CT_DOUBLE = 15,
  CT_LONGDOUBLE = 16,
  CT_ENUM = 17,
  CT_POINTER = 18,
  CT_ARRAY = 19,
  CT_STRUCT = 20
};

static int ct_is_integer(int k) {
  return (k >= CT_BOOL && k <= CT_ULONGLONG) || k == CT_ENUM;
}
static int ct_is_float(int k) {
  return k == CT_FLOAT || k == CT_DOUBLE || k == CT_LONGDOUBLE;
}
static int ct_is_unsigned(int k) {
  return k == CT_BOOL || k == CT_UCHAR || k == CT_USHORT || k == CT_UINT ||
         k == CT_ULONG || k == CT_ULONGLONG;
}
static int ct_bits(int k) {
  switch (k) {
    case CT_BOOL: return 1;
    case CT_CHAR:
    case CT_SCHAR:
    case CT_UCHAR: return 8;
    case CT_SHORT:
    case CT_USHORT: return 16;
    case CT_INT:
    case CT_UINT:
    case CT_LONG:
    case CT_ULONG:
    case CT_FLOAT:
    case CT_ENUM: return 32;
    case CT_LONGLONG:
    case CT_ULONGLONG:
    case CT_DOUBLE:
    case CT_LONGDOUBLE:
    case CT_POINTER: return 64;
    default: return 0;
  }
}

static double ct_normalize(double v, int kind) {
  if (!isfinite(v)) return v;
  double t = trunc(v);
  if (kind == CT_BOOL) return t != 0.0 ? 1.0 : 0.0;
  int bits = ct_bits(kind);
  int uns = ct_is_unsigned(kind);
  if (bits == 64) {
    double mod = 18446744073709551616.0;
    double r = fmod(t, mod);
    if (r < 0.0) r += mod;
    if (!uns && r >= 9223372036854775808.0) r -= mod;
    return r;
  }
  double mod = ldexp(1.0, bits);
  double r = fmod(t, mod);
  if (r < 0.0) r += mod;
  if (!uns && r >= mod / 2.0) r -= mod;
  return r;
}

static uint64_t ct_to_bits(double v, int kind) {
  double n = ct_normalize(v, kind);
  int bits = ct_bits(kind);
  uint64_t mask = bits >= 64 ? ~0ULL : ((1ULL << bits) - 1ULL);
  if (ct_is_unsigned(kind)) return (uint64_t)n & mask;
  if (n < 0.0) return (uint64_t)(int64_t)n & mask;
  return (uint64_t)n & mask;
}

static double ct_from_bits(uint64_t bits, int kind) {
  int width = ct_bits(kind);
  uint64_t mask = width >= 64 ? ~0ULL : ((1ULL << width) - 1ULL);
  bits &= mask;
  if (ct_is_unsigned(kind)) return (double)bits;
  if (width < 64 && (bits & (1ULL << (width - 1)))) bits |= ~mask;
  return (double)(int64_t)bits;
}

static double as_c_number(uint64_t v) {
  if (v == VM_TRUE) return 1.0;
  if (v == VM_FALSE) return 0.0;
  if (is_boxed(v)) {
    fprintf(stderr, "runtime error: C numeric operation requires number\n");
    exit(2);
  }
  DoubleBits db;
  db.u = v;
  return db.d;
}

uint64_t mini_rt_c_cast(uint64_t v, uint32_t fromArg, uint32_t toArg) {
  int from = (int)fromArg;
  int to = (int)toArg;
  if (to == CT_UNKNOWN) return v;
  if (to == CT_VOID) return VM_NIL;
  if (to == CT_POINTER) {
    if (from == CT_POINTER) return v;  // 原始地址直接保留
    if (v == VM_TRUE) return 1;
    if (v == VM_FALSE) return 0;
    double d = as_c_number(v);
    return (uint64_t)(int64_t)trunc(d);
  }
  if (from == CT_POINTER) {
    uint64_t raw = v;
    if (to == CT_BOOL) return box_bool(raw != 0);
    double d = (double)raw;
    if (to == CT_FLOAT) return box_number((double)(float)d);
    if (to == CT_DOUBLE || to == CT_LONGDOUBLE) return box_number(d);
    if (ct_is_integer(to)) return box_number(ct_normalize(d, to));
    return box_number(d);
  }
  if (to == CT_BOOL) {
    if (v == VM_TRUE || v == VM_FALSE) return v;
    if (v == VM_NIL) return VM_FALSE;
    if (!is_boxed(v)) {
      DoubleBits db;
      db.u = v;
      return box_bool(db.d != 0.0);
    }
    fprintf(stderr, "runtime error: cannot cast to bool\n");
    exit(2);
  }
  double d = as_c_number(v);
  if (to == CT_FLOAT) {
    return box_number((double)(float)d);
  }
  if (to == CT_DOUBLE || to == CT_LONGDOUBLE) {
    return box_number(d);
  }
  if (ct_is_integer(to)) {
    return box_number(ct_normalize(d, to));
  }
  return v;
}

uint64_t mini_rt_c_truthy(uint64_t v) {
  if (v == VM_TRUE || v == VM_FALSE) return v;
  if (v == VM_NIL) return VM_FALSE;
  if (!is_boxed(v)) {
    DoubleBits db;
    db.u = v;
    return box_bool(db.d != 0.0);
  }
  if (is_string(v)) return VM_TRUE;
  fprintf(stderr, "runtime error: cannot convert value to bool\n");
  exit(2);
}

uint64_t mini_rt_c_ibin(uint32_t op, uint32_t kindArg, uint64_t av,
                        uint64_t bv) {
  int kind = (int)kindArg;
  double a = ct_normalize(as_c_number(av), kind);
  double b = ct_normalize(as_c_number(bv), kind);
  int bits = ct_bits(kind);
  uint64_t mask = bits >= 64 ? ~0ULL : ((1ULL << bits) - 1ULL);
  double result = 0.0;
  switch (op) {
    case 0: result = ct_normalize(a + b, kind); break;
    case 1: result = ct_normalize(a - b, kind); break;
    case 2: result = ct_normalize(a * b, kind); break;
    case 3:
      if (ct_is_unsigned(kind)) {
        uint64_t ua = ct_to_bits(a, kind), ub = ct_to_bits(b, kind);
        if (ub == 0) {
          fprintf(stderr, "runtime error: integer division by zero\n");
          exit(2);
        }
        result = ct_from_bits(ua / ub, kind);
      } else {
        int64_t sa = (int64_t)a, sb = (int64_t)b;
        if (sb == 0) {
          fprintf(stderr, "runtime error: integer division by zero\n");
          exit(2);
        }
        result = ct_normalize((double)(sa / sb), kind);
      }
      break;
    case 4:
      if (ct_is_unsigned(kind)) {
        uint64_t ua = ct_to_bits(a, kind), ub = ct_to_bits(b, kind);
        if (ub == 0) {
          fprintf(stderr, "runtime error: integer modulo by zero\n");
          exit(2);
        }
        result = ct_from_bits(ua % ub, kind);
      } else {
        int64_t sa = (int64_t)a, sb = (int64_t)b;
        if (sb == 0) {
          fprintf(stderr, "runtime error: integer modulo by zero\n");
          exit(2);
        }
        result = ct_normalize((double)(sa % sb), kind);
      }
      break;
    case 5: result = ct_from_bits(ct_to_bits(a, kind) & ct_to_bits(b, kind), kind); break;
    case 6: result = ct_from_bits(ct_to_bits(a, kind) | ct_to_bits(b, kind), kind); break;
    case 7: result = ct_from_bits(ct_to_bits(a, kind) ^ ct_to_bits(b, kind), kind); break;
    case 8: {
      uint64_t count = ct_to_bits(b, kind) & (uint64_t)(bits - 1);
      result = ct_from_bits((ct_to_bits(a, kind) << count) & mask, kind);
      break;
    }
    case 9: {
      uint64_t count = ct_to_bits(b, kind) & (uint64_t)(bits - 1);
      if (ct_is_unsigned(kind)) {
        result = ct_from_bits(ct_to_bits(a, kind) >> count, kind);
      } else {
        int64_t sv = (int64_t)a;
        result = ct_from_bits(((uint64_t)(sv >> count)) & mask, kind);
      }
      break;
    }
    default: break;
  }
  return box_number(result);
}

uint64_t mini_rt_c_iun(uint32_t op, uint32_t kindArg, uint64_t av) {
  int kind = (int)kindArg;
  double a = ct_normalize(as_c_number(av), kind);
  if (op == 0) return box_number(ct_normalize(-a, kind));
  return box_number(ct_from_bits(~ct_to_bits(a, kind), kind));
}

uint64_t mini_rt_c_icmp(uint32_t cmp, uint32_t kindArg, uint64_t av,
                        uint64_t bv) {
  int kind = (int)kindArg;
  double a = ct_normalize(as_c_number(av), kind);
  double b = ct_normalize(as_c_number(bv), kind);
  int res = 0;
  switch (cmp) {
    case 0: res = a == b; break;
    case 1: res = a != b; break;
    case 2: res = a < b; break;
    case 3: res = a <= b; break;
    case 4: res = a > b; break;
    case 5: res = a >= b; break;
    default: break;
  }
  return box_bool(res);
}

/* ---------- C 内存 / 指针 / 结构体运行时 ---------- */
#define MINI_C_ARENA_SIZE (8u * 1024u * 1024u)
static unsigned char g_c_mem[MINI_C_ARENA_SIZE];
static size_t g_c_top = 8;
static size_t g_c_marks[4096];
static int g_c_mark_sp = 0;
uint64_t mini_c_globals_base = 0;

static uintptr_t c_alloc(uint32_t size) {
  size_t aligned = ((size_t)size + 7u) & ~(size_t)7u;
  if (g_c_top + aligned > MINI_C_ARENA_SIZE) {
    fprintf(stderr, "runtime error: C memory arena exhausted\n");
    exit(2);
  }
  uintptr_t addr = (uintptr_t)(g_c_mem + g_c_top);
  g_c_top += aligned;
  if (aligned > 0) memset((void *)addr, 0, aligned);
  return addr;
}

void mini_rt_c_globals_enter(uint32_t size) {
  mini_c_globals_base = (uint64_t)c_alloc(size);
}

uint64_t mini_rt_c_frame_enter(uint32_t size) {
  if (g_c_mark_sp >= 4096) {
    fprintf(stderr, "runtime error: C frame stack overflow\n");
    exit(2);
  }
  g_c_marks[g_c_mark_sp++] = g_c_top;
  return (uint64_t)c_alloc(size);
}

void mini_rt_c_frame_leave(void) {
  if (g_c_mark_sp <= 0) return;
  g_c_top = g_c_marks[--g_c_mark_sp];
}

uint64_t mini_rt_c_load(uint64_t addr, uint32_t kindArg) {
  int kind = (int)kindArg;
  void *p = (void *)(uintptr_t)addr;
  if (kind == CT_POINTER) {
    uint64_t raw = 0;
    memcpy(&raw, p, 8);
    return raw;
  }
  if (kind == CT_BOOL) {
    uint8_t b = 0;
    memcpy(&b, p, 1);
    return box_bool(b != 0);
  }
  if (ct_is_integer(kind)) {
    int bytes = ct_bits(kind) / 8;
    uint64_t raw = 0;
    memcpy(&raw, p, (size_t)bytes);
    return box_number(ct_from_bits(raw, kind));
  }
  if (kind == CT_FLOAT) {
    float f = 0.0f;
    memcpy(&f, p, 4);
    return box_number((double)f);
  }
  if (kind == CT_DOUBLE || kind == CT_LONGDOUBLE) {
    double d = 0.0;
    memcpy(&d, p, 8);
    return box_number(d);
  }
  fprintf(stderr, "runtime error: unsupported C load type\n");
  exit(2);
}

uint64_t mini_rt_c_store(uint64_t addr, uint64_t val, uint32_t kindArg) {
  int kind = (int)kindArg;
  void *p = (void *)(uintptr_t)addr;
  if (kind == CT_POINTER) {
    uint64_t raw = val;
    memcpy(p, &raw, 8);
    return raw;
  }
  if (kind == CT_BOOL) {
    int b = 0;
    if (val == VM_TRUE) {
      b = 1;
    } else if (val == VM_FALSE || val == VM_NIL) {
      b = 0;
    } else if (!is_boxed(val)) {
      DoubleBits db;
      db.u = val;
      b = db.d != 0.0;
    } else {
      fprintf(stderr, "runtime error: cannot cast to bool\n");
      exit(2);
    }
    uint8_t bb = (uint8_t)(b ? 1 : 0);
    memcpy(p, &bb, 1);
    return box_bool(b);
  }
  double d = as_c_number(val);
  if (ct_is_integer(kind)) {
    double n = ct_normalize(d, kind);
    uint64_t raw = ct_to_bits(n, kind);
    int bytes = ct_bits(kind) / 8;
    memcpy(p, &raw, (size_t)bytes);
    return box_number(n);
  }
  if (kind == CT_FLOAT) {
    float f = (float)d;
    memcpy(p, &f, 4);
    return box_number((double)f);
  }
  if (kind == CT_DOUBLE || kind == CT_LONGDOUBLE) {
    memcpy(p, &d, 8);
    return box_number(d);
  }
  fprintf(stderr, "runtime error: unsupported C store type\n");
  exit(2);
}

void mini_rt_c_memzero(uint64_t addr, uint32_t size) {
  if (size > 0) memset((void *)(uintptr_t)addr, 0, (size_t)size);
}

uint64_t mini_rt_c_copy(uint64_t dest, uint64_t src, uint32_t size) {
  if (size > 0) memmove((void *)(uintptr_t)dest, (void *)(uintptr_t)src, (size_t)size);
  return dest;
}

uint64_t mini_rt_c_padd(uint64_t ptr, uint64_t offVal, uint32_t elemSize,
                        uint32_t isSub) {
  double off = 0.0;
  if (offVal == VM_TRUE) {
    off = 1.0;
  } else if (offVal == VM_FALSE) {
    off = 0.0;
  } else {
    off = as_c_number(offVal);
  }
  int64_t idx = (int64_t)trunc(off);
  uint64_t delta = (uint64_t)(idx * (int64_t)elemSize);
  return isSub ? ptr - delta : ptr + delta;
}

uint64_t mini_rt_c_pdiff(uint64_t a, uint64_t b, uint32_t elemSize) {
  int64_t sz = elemSize > 0 ? (int64_t)elemSize : 1;
  return box_number((double)((int64_t)(a - b) / sz));
}

uint64_t mini_rt_c_incdec(uint64_t addr, uint32_t kindArg, uint32_t packed) {
  int kind = (int)kindArg;
  int elemSize = (int)(packed >> 2);
  int inc = (int)(packed & 1u);
  int prefix = (int)((packed >> 1) & 1u);
  void *p = (void *)(uintptr_t)addr;
  if (kind == CT_POINTER) {
    uint64_t old = 0;
    memcpy(&old, p, 8);
    uint64_t nv = inc ? old + (uint64_t)elemSize : old - (uint64_t)elemSize;
    memcpy(p, &nv, 8);
    return prefix ? nv : old;
  }
  if (kind == CT_BOOL) {
    uint8_t b = 0;
    memcpy(&b, p, 1);
    int old = b != 0;
    uint8_t nb = (uint8_t)(inc ? 1 : 0);
    memcpy(p, &nb, 1);
    return box_bool(prefix ? nb : old);
  }
  if (ct_is_integer(kind) || kind == CT_FLOAT) {
    double old = 0.0;
    if (kind == CT_FLOAT) {
      float f = 0.0f;
      memcpy(&f, p, 4);
      old = (double)f;
    } else {
      uint64_t raw = 0;
      int bytes = ct_bits(kind) / 8;
      memcpy(&raw, p, (size_t)bytes);
      old = ct_from_bits(raw, kind);
    }
    double nv = old + (inc ? 1.0 : -1.0);
    if (kind == CT_FLOAT) {
      nv = (double)(float)nv;
    } else {
      nv = ct_normalize(nv, kind);
    }
    mini_rt_c_store(addr, box_number(nv), kindArg);
    return box_number(prefix ? nv : old);
  }
  fprintf(stderr, "runtime error: unsupported ++/-- type\n");
  exit(2);
}

void mini_rt_print(uint64_t v) {
  if (!is_boxed(v)) {
    DoubleBits db;
    db.u = v;
    double d = db.d;
    if (isfinite(d) && trunc(d) == d && fabs(d) < 1e15) {
      printf("%.0f\n", d);
    } else {
      printf("%g\n", d);
    }
    return;
  }
  if (v == VM_NIL) {
    printf("nil\n");
  } else if (v == VM_TRUE) {
    printf("true\n");
  } else if (v == VM_FALSE) {
    printf("false\n");
  } else if (is_string(v)) {
    printf("%s\n", as_string(v, 0, 0, "invalid string"));
  } else {
    printf("nil\n");
  }
}
