#include "ir_optimizer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mini {

namespace {

// ---------- 字符串工具 ----------

bool isSpaceChar(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

std::string trim(const std::string& s) {
  std::size_t a = 0;
  std::size_t b = s.size();
  while (a < b && isSpaceChar(s[a])) ++a;
  while (b > a && isSpaceChar(s[b - 1])) --b;
  return s.substr(a, b - a);
}

bool startsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() &&
         s.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool isTokenChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' ||
         c == '.' || c == '$';
}

std::vector<std::string> collectTokens(const std::string& text) {
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '%' || text[i] == '@') {
      const std::size_t start = i;
      ++i;
      while (i < text.size() && isTokenChar(text[i])) ++i;
      out.push_back(text.substr(start, i - start));
    } else {
      ++i;
    }
  }
  return out;
}

bool isAfterLabelWord(const std::string& text, std::size_t pos) {
  std::size_t i = pos;
  while (i > 0 && isSpaceChar(text[i - 1])) --i;
  const std::string word = "label";
  if (i < word.size()) return false;
  if (text.compare(i - word.size(), word.size(), word) != 0) return false;
  if (i > word.size() && isTokenChar(text[i - word.size() - 1])) return false;
  return true;
}

// 只替换独立的 token（例如 %t1 不会误替换 %t10）
std::string replaceToken(const std::string& text, const std::string& name,
                         const std::string& replacement) {
  if (name.empty()) return text;
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    if (text.compare(i, name.size(), name) == 0) {
      const std::size_t end = i + name.size();
      const bool beforeOk = (i == 0) || !isTokenChar(text[i - 1]);
      const bool afterOk = (end >= text.size()) || !isTokenChar(text[end]);
      if (beforeOk && afterOk) {
        out += replacement;
        i = end;
        continue;
      }
    }
    out.push_back(text[i]);
    ++i;
  }
  return out;
}

std::string stripAnyType(const std::string& part) {
  const std::string t = trim(part);
  const std::size_t sp = t.find(' ');
  if (sp != std::string::npos) {
    const std::string first = t.substr(0, sp);
    if (first == "double" || first == "i1" || first == "i32" || first == "ptr") {
      return trim(t.substr(sp + 1));
    }
  }
  return t;
}

std::vector<std::string> splitByComma(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  int paren = 0;
  for (const char c : s) {
    if (c == '(') ++paren;
    else if (c == ')') --paren;
    if (c == ',' && paren == 0) {
      out.push_back(trim(cur));
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(trim(cur));
  return out;
}

// ---------- 轻量 IR 结构 ----------

struct Inst {
  std::string result;  // 例如 "%t0"；无结果时为空
  std::string opcode;  // 例如 "fadd" / "load" / "br" / "call"
  std::string rest;    // opcode 之后的文本（类型 + 操作数）
  bool removed = false;
};

struct Block {
  std::string label;
  std::vector<Inst> insts;
};

struct Func {
  std::string header;  // define ... {
  std::vector<Block> blocks;
};

struct Module {
  std::vector<std::string> prelude;
  std::vector<Func> funcs;
};

bool parseModule(const std::string& text, Module& out) {
  std::istringstream in(text);
  std::string line;
  Func* current = nullptr;
  bool sawFunc = false;

  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::string trimmed = trim(line);

    if (current != nullptr) {
      if (trimmed == "}") {
        current = nullptr;
        continue;
      }
      if (trimmed.empty()) continue;
      if (endsWith(trimmed, ":") && trimmed.find(' ') == std::string::npos) {
        Block block;
        block.label = trimmed.substr(0, trimmed.size() - 1);
        current->blocks.push_back(std::move(block));
        continue;
      }
      if (current->blocks.empty()) {
        Block block;
        block.label = "entry";
        current->blocks.push_back(std::move(block));
      }
      Inst inst;
      const std::size_t eq = trimmed.find(" = ");
      if (!trimmed.empty() && trimmed[0] == '%' && eq != std::string::npos) {
        inst.result = trimmed.substr(0, eq);
        const std::string remainder = trim(trimmed.substr(eq + 3));
        const std::size_t sp = remainder.find(' ');
        if (sp == std::string::npos) {
          inst.opcode = remainder;
        } else {
          inst.opcode = remainder.substr(0, sp);
          inst.rest = trim(remainder.substr(sp + 1));
        }
      } else {
        const std::size_t sp = trimmed.find(' ');
        if (sp == std::string::npos) {
          inst.opcode = trimmed;
        } else {
          inst.opcode = trimmed.substr(0, sp);
          inst.rest = trim(trimmed.substr(sp + 1));
        }
      }
      current->blocks.back().insts.push_back(std::move(inst));
      continue;
    }

    if (startsWith(trimmed, "define ")) {
      Func fn;
      fn.header = trimmed;
      out.funcs.push_back(std::move(fn));
      current = &out.funcs.back();
      sawFunc = true;
      continue;
    }
    if (!sawFunc) out.prelude.push_back(line);
  }
  return !out.funcs.empty();
}

std::string printModule(const Module& module) {
  std::ostringstream out;
  for (const auto& line : module.prelude) out << line << "\n";
  for (const auto& fn : module.funcs) {
    out << fn.header << "\n";
    for (const auto& block : fn.blocks) {
      out << block.label << ":\n";
      for (const auto& inst : block.insts) {
        if (inst.removed) continue;
        out << "  ";
        if (!inst.result.empty()) out << inst.result << " = ";
        out << inst.opcode;
        if (!inst.rest.empty()) out << " " << inst.rest;
        out << "\n";
      }
    }
    out << "}\n";
  }
  return out.str();
}

// ---------- 常量表示 ----------

struct Constant {
  enum class Kind { None, Double, Bool, Ptr };
  Kind kind = Kind::None;
  double num = 0.0;
  bool flag = false;
  std::string ptr;
};

const char* llvmTypeName(Constant::Kind kind) {
  switch (kind) {
    case Constant::Kind::Double: return "double";
    case Constant::Kind::Bool: return "i1";
    case Constant::Kind::Ptr: return "ptr";
    default: return "";
  }
}

std::string formatDouble(double value) {
  std::ostringstream out;
  out << std::setprecision(17) << value;
  std::string text = out.str();
  if (text.find('.') == std::string::npos &&
      text.find('e') == std::string::npos &&
      text.find('E') == std::string::npos) {
    text += ".0";
  }
  return text;
}

std::string constantText(const Constant& c) {
  switch (c.kind) {
    case Constant::Kind::Double: return formatDouble(c.num);
    case Constant::Kind::Bool: return c.flag ? "true" : "false";
    case Constant::Kind::Ptr: return c.ptr;
    default: return "";
  }
}

bool parseDoubleLiteral(const std::string& raw, double& out) {
  const std::string t = trim(raw);
  if (t.empty()) return false;
  char* end = nullptr;
  const double value = std::strtod(t.c_str(), &end);
  if (end == t.c_str() || *end != '\0' || !std::isfinite(value)) return false;
  out = value;
  return true;
}

Constant parseValueConstant(const std::string& text) {
  const std::string t = trim(text);
  if (t == "true") {
    Constant c;
    c.kind = Constant::Kind::Bool;
    c.flag = true;
    return c;
  }
  if (t == "false") {
    Constant c;
    c.kind = Constant::Kind::Bool;
    c.flag = false;
    return c;
  }
  if (!t.empty() && t[0] == '@') {
    Constant c;
    c.kind = Constant::Kind::Ptr;
    c.ptr = t;
    return c;
  }
  double value = 0.0;
  if (parseDoubleLiteral(t, value)) {
    Constant c;
    c.kind = Constant::Kind::Double;
    c.num = value;
    return c;
  }
  return {};
}

bool isPureOpcode(const std::string& op) {
  static const char* kPure[] = {
      "alloca", "load", "fadd", "fsub", "fmul", "fdiv", "frem", "fneg",
      "fcmp", "icmp", "xor", "select", "phi", "zext", "sext", "trunc",
      "bitcast", "getelementptr"};
  for (const char* p : kPure) {
    if (op == p) return true;
  }
  return false;
}

// ---------- 常量折叠 + 块内内存常量传播 + 分支/select 化简 ----------

int foldFunction(Func& fn) {
  int folded = 0;

  // 每个 SSA 结果名在哪些基本块被使用（只折叠“仅当前块使用”的值，避免跨块悬空）
  std::unordered_map<std::string, std::set<int>> useBlocks;
  for (std::size_t bi = 0; bi < fn.blocks.size(); ++bi) {
    for (const auto& inst : fn.blocks[bi].insts) {
      if (inst.removed) continue;
      for (const auto& tok : collectTokens(inst.rest)) {
        useBlocks[tok].insert(static_cast<int>(bi));
      }
    }
  }

  for (std::size_t bi = 0; bi < fn.blocks.size(); ++bi) {
    Block& block = fn.blocks[bi];
    std::unordered_map<std::string, Constant> constMap;  // 块内折叠出的 SSA 常量
    std::unordered_map<std::string, Constant> memConst;  // 块内已知的 @g / %v 常量

    const auto localOnly = [&](const std::string& name) {
      const auto it = useBlocks.find(name);
      if (it == useBlocks.end()) return true;
      for (const int b : it->second) {
        if (b != static_cast<int>(bi)) return false;
      }
      return true;
    };

    const auto resolveRest = [&](std::string& rest) {
      for (const auto& kv : constMap) {
        rest = replaceToken(rest, kv.first, constantText(kv.second));
      }
    };

    for (auto& inst : block.insts) {
      if (inst.removed) continue;
      resolveRest(inst.rest);
      const std::string op = inst.opcode;

      auto foldResult = [&](const Constant& value) -> bool {
        if (inst.result.empty() || !localOnly(inst.result)) return false;
        constMap[inst.result] = value;
        inst.removed = true;
        ++folded;
        return true;
      };

      if (op == "store") {
        const auto parts = splitByComma(inst.rest);
        if (parts.size() == 2) {
          const std::string ptr = stripAnyType(parts[1]);
          if (startsWith(ptr, "@g.") || startsWith(ptr, "%v.")) {
            const Constant v = parseValueConstant(stripAnyType(parts[0]));
            if (v.kind == Constant::Kind::None) {
              memConst.erase(ptr);
            } else {
              memConst[ptr] = v;
            }
          }
        }
        continue;
      }

      if (op == "load") {
        const auto parts = splitByComma(inst.rest);
        if (parts.size() != 2) continue;
        const std::string type = trim(parts[0]);
        const std::string ptr = stripAnyType(parts[1]);
        const auto found = memConst.find(ptr);
        if (found == memConst.end()) continue;
        const Constant& v = found->second;
        if (type == llvmTypeName(v.kind)) {
          foldResult(v);
        }
        continue;
      }

      if (op == "fadd" || op == "fsub" || op == "fmul" || op == "fdiv" ||
          op == "frem") {
        const auto parts = splitByComma(inst.rest);
        if (parts.size() != 2) continue;
        const Constant a = parseValueConstant(stripAnyType(parts[0]));
        const Constant b = parseValueConstant(trim(parts[1]));
        if (a.kind != Constant::Kind::Double ||
            b.kind != Constant::Kind::Double) {
          continue;
        }
        if ((op == "fdiv" || op == "frem") && b.num == 0.0) continue;
        double result = 0.0;
        if (op == "fadd") result = a.num + b.num;
        else if (op == "fsub") result = a.num - b.num;
        else if (op == "fmul") result = a.num * b.num;
        else if (op == "fdiv") result = a.num / b.num;
        else result = std::fmod(a.num, b.num);
        if (!std::isfinite(result)) continue;
        Constant c;
        c.kind = Constant::Kind::Double;
        c.num = result;
        foldResult(c);
        continue;
      }

      if (op == "fneg") {
        const Constant a = parseValueConstant(stripAnyType(inst.rest));
        if (a.kind != Constant::Kind::Double) continue;
        Constant c;
        c.kind = Constant::Kind::Double;
        c.num = -a.num;
        foldResult(c);
        continue;
      }

      if (op == "fcmp" || op == "icmp") {
        const std::size_t sp = inst.rest.find(' ');
        if (sp == std::string::npos) continue;
        const std::string pred = inst.rest.substr(0, sp);
        const auto parts = splitByComma(inst.rest.substr(sp + 1));
        if (parts.size() != 2) continue;
        const Constant a = parseValueConstant(stripAnyType(parts[0]));
        const Constant b = parseValueConstant(trim(parts[1]));
        if (a.kind == Constant::Kind::Double &&
            b.kind == Constant::Kind::Double) {
          bool r = false;
          if (pred == "oeq") r = a.num == b.num;
          else if (pred == "one") r = a.num != b.num;
          else if (pred == "olt") r = a.num < b.num;
          else if (pred == "ole") r = a.num <= b.num;
          else if (pred == "ogt") r = a.num > b.num;
          else if (pred == "oge") r = a.num >= b.num;
          else continue;
          Constant c;
          c.kind = Constant::Kind::Bool;
          c.flag = r;
          foldResult(c);
        } else if (a.kind == Constant::Kind::Bool &&
                   b.kind == Constant::Kind::Bool) {
          bool r = false;
          if (pred == "eq") r = a.flag == b.flag;
          else if (pred == "ne") r = a.flag != b.flag;
          else continue;
          Constant c;
          c.kind = Constant::Kind::Bool;
          c.flag = r;
          foldResult(c);
        }
        continue;
      }

      if (op == "xor") {
        const auto parts = splitByComma(inst.rest);
        if (parts.size() != 2) continue;
        const Constant a = parseValueConstant(stripAnyType(parts[0]));
        const Constant b = parseValueConstant(trim(parts[1]));
        if (a.kind != Constant::Kind::Bool ||
            b.kind != Constant::Kind::Bool) {
          continue;
        }
        Constant c;
        c.kind = Constant::Kind::Bool;
        c.flag = a.flag != b.flag;
        foldResult(c);
        continue;
      }

      if (op == "select") {
        const auto parts = splitByComma(inst.rest);
        if (parts.size() != 3) continue;
        const Constant cond = parseValueConstant(stripAnyType(parts[0]));
        if (cond.kind != Constant::Kind::Bool) continue;
        const Constant chosen =
            parseValueConstant(stripAnyType(cond.flag ? parts[1] : parts[2]));
        if (chosen.kind == Constant::Kind::None) continue;
        foldResult(chosen);
        continue;
      }

      if (op == "br") {
        if (!startsWith(inst.rest, "i1 ")) continue;
        const auto parts = splitByComma(inst.rest);
        if (parts.size() != 3) continue;
        const Constant cond = parseValueConstant(stripAnyType(parts[0]));
        if (cond.kind != Constant::Kind::Bool) continue;
        const std::string chosen =
            trim(cond.flag ? parts[1] : parts[2]);  // "label %xxx"
        if (!startsWith(chosen, "label ")) continue;
        const std::string target = trim(chosen.substr(6));
        if (!target.empty() && target[0] == '%') {
          inst.rest = "label " + target;
          ++folded;
        }
        continue;
      }

      if (op == "call") {
        // 用户函数可能修改全局变量，保守地清空内存常量表；printf 不影响
        if (inst.rest.find("@fn.") != std::string::npos) memConst.clear();
        continue;
      }
    }
  }
  return folded;
}

// ---------- 死代码消除 ----------

int dceFunction(Func& fn) {
  int removed = 0;
  bool changed = true;
  while (changed) {
    changed = false;
    std::unordered_map<std::string, int> uses;
    for (const auto& block : fn.blocks) {
      for (const auto& inst : block.insts) {
        if (inst.removed) continue;
        for (const auto& tok : collectTokens(inst.rest)) {
          uses[tok]++;
        }
      }
    }
    for (auto& block : fn.blocks) {
      for (auto& inst : block.insts) {
        if (inst.removed) continue;
        if (inst.result.empty() || !isPureOpcode(inst.opcode)) continue;
        const auto found = uses.find(inst.result);
        if (found == uses.end() || found->second == 0) {
          inst.removed = true;
          ++removed;
          changed = true;
          break;  // 重新统计使用次数
        }
      }
      if (changed) break;
    }
  }
  return removed;
}

// ---------- 活跃变量分析（块级迭代数据流） ----------

bool isTrackedVar(const std::string& tok) {
  if (tok.size() < 2) return false;
  if (tok[0] == '@') return startsWith(tok, "@g.");
  return tok[0] == '%';
}

std::vector<std::string> collectVarUses(const std::string& rest) {
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < rest.size()) {
    if (rest[i] == '%' || rest[i] == '@') {
      const std::size_t start = i;
      ++i;
      while (i < rest.size() && isTokenChar(rest[i])) ++i;
      const std::string tok = rest.substr(start, i - start);
      if (!isAfterLabelWord(rest, start) && isTrackedVar(tok)) {
        out.push_back(tok);
      }
    } else {
      ++i;
    }
  }
  return out;
}

std::string functionName(const std::string& header) {
  const std::size_t at = header.find('@');
  if (at == std::string::npos) return "?";
  std::size_t end = at + 1;
  while (end < header.size() && isTokenChar(header[end])) ++end;
  return header.substr(at, end - at);
}

// phi 操作数形如：double [ %x, %pred ], [ 1.0, %entry ]
std::vector<std::pair<std::string, std::string>> parsePhiOperands(
    const std::string& rest) {
  std::vector<std::pair<std::string, std::string>> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t open = rest.find('[', pos);
    if (open == std::string::npos) break;
    const std::size_t close = rest.find(']', open + 1);
    if (close == std::string::npos) break;
    const std::string inside = rest.substr(open + 1, close - open - 1);
    const auto parts = splitByComma(inside);
    if (parts.size() == 2) {
      out.emplace_back(trim(parts[0]), trim(parts[1]));
    }
    pos = close + 1;
  }
  return out;
}

void appendLiveness(const Func& fn, std::ostringstream& report) {
  const std::size_t n = fn.blocks.size();
  if (n == 0) return;

  std::unordered_map<std::string, int> labelIndex;
  for (std::size_t i = 0; i < n; ++i) labelIndex[fn.blocks[i].label] = static_cast<int>(i);

  std::vector<std::set<std::string>> uses(n);
  std::vector<std::set<std::string>> defs(n);
  std::vector<std::vector<int>> succs(n);

  // 函数入口参数：视为 entry 块的 def
  for (const auto& tok : collectTokens(fn.header)) {
    if (tok.size() > 1 && tok[0] == '%') defs[0].insert(tok);
  }

  for (std::size_t bi = 0; bi < n; ++bi) {
    const Block& block = fn.blocks[bi];
    for (const auto& inst : block.insts) {
      if (inst.removed) continue;
      if (!inst.result.empty() && isTrackedVar(inst.result)) {
        defs[bi].insert(inst.result);
      }

      if (inst.opcode == "phi") {
        for (const auto& pair : parsePhiOperands(inst.rest)) {
          const std::string& value = pair.first;
          const std::string& pred = pair.second;
          if (!value.empty() && (value[0] == '%' || value[0] == '@') &&
              isTrackedVar(value)) {
            // phi 中的前驱是 "%label"，labelIndex 的键不带 '%'
            const std::string label =
                (!pred.empty() && pred[0] == '%') ? pred.substr(1) : pred;
            const auto it = labelIndex.find(label);
            if (it != labelIndex.end()) {
              uses[static_cast<std::size_t>(it->second)].insert(value);
            }
          }
        }
        continue;
      }

      if (inst.opcode == "br") {
        std::size_t pos = 0;
        while (true) {
          const std::size_t at = inst.rest.find("label ", pos);
          if (at == std::string::npos) break;
          std::size_t j = at + 6;
          while (j < inst.rest.size() && isSpaceChar(inst.rest[j])) ++j;
          if (j < inst.rest.size() && inst.rest[j] == '%') {
            const std::size_t start = j + 1;  // 跳过 '%'
            j = start;
            while (j < inst.rest.size() && isTokenChar(inst.rest[j])) ++j;
            const std::string label = inst.rest.substr(start, j - start);
            const auto it = labelIndex.find(label);
            if (it != labelIndex.end()) {
              succs[bi].push_back(it->second);
            }
            pos = j;
          } else {
            pos = at + 6;
          }
        }
      }

      for (const auto& tok : collectVarUses(inst.rest)) {
        uses[bi].insert(tok);
      }
    }
  }

  std::vector<std::set<std::string>> liveIn(n);
  std::vector<std::set<std::string>> liveOut(n);
  std::vector<std::set<std::string>> out(n);
  std::vector<std::set<std::string>> in(n);

  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t bi = n; bi-- > 0;) {
      std::set<std::string> newOut;
      for (const int s : succs[bi]) {
        newOut.insert(in[static_cast<std::size_t>(s)].begin(),
                      in[static_cast<std::size_t>(s)].end());
      }
      std::set<std::string> newIn = uses[bi];
      for (const auto& name : newOut) {
        if (defs[bi].count(name) == 0) newIn.insert(name);
      }
      if (newIn != in[bi] || newOut != out[bi]) {
        in[bi] = std::move(newIn);
        out[bi] = std::move(newOut);
        changed = true;
      }
    }
  }
  liveIn = in;
  liveOut = out;

  const auto appendSet = [&report](const std::set<std::string>& s) {
    report << "{";
    if (!s.empty()) {
      report << " ";
      bool first = true;
      for (const auto& name : s) {
        if (!first) report << ", ";
        report << name;
        first = false;
      }
    }
    report << " }";
  };

  report << "function " << functionName(fn.header) << "\n";
  for (std::size_t bi = 0; bi < n; ++bi) {
    report << "  block " << fn.blocks[bi].label << ": live_in = ";
    appendSet(liveIn[bi]);
    report << " live_out = ";
    appendSet(liveOut[bi]);
    report << "\n";
  }
}

// ---------- CFG / 支配树 / mem2reg / 跨块常量传播 ----------

struct Cfg {
  std::vector<std::vector<int>> succ;
  std::vector<std::vector<int>> pred;
  std::vector<bool> reachable;
  std::unordered_map<std::string, int> labelIndex;
};

Cfg buildCfg(const Func& fn) {
  const std::size_t n = fn.blocks.size();
  Cfg cfg;
  cfg.succ.assign(n, {});
  cfg.pred.assign(n, {});
  cfg.reachable.assign(n, false);
  for (std::size_t i = 0; i < n; ++i) {
    cfg.labelIndex[fn.blocks[i].label] = static_cast<int>(i);
  }
  const auto addEdge = [&](int from, int to) {
    cfg.succ[static_cast<std::size_t>(from)].push_back(to);
    cfg.pred[static_cast<std::size_t>(to)].push_back(from);
  };
  for (std::size_t i = 0; i < n; ++i) {
    for (const auto& inst : fn.blocks[i].insts) {
      if (inst.removed || inst.opcode != "br") continue;
      std::size_t pos = 0;
      while (true) {
        const std::size_t at = inst.rest.find("label ", pos);
        if (at == std::string::npos) break;
        std::size_t j = at + 6;
        while (j < inst.rest.size() && isSpaceChar(inst.rest[j])) ++j;
        if (j < inst.rest.size() && inst.rest[j] == '%') {
          const std::size_t start = j + 1;
          j = start;
          while (j < inst.rest.size() && isTokenChar(inst.rest[j])) ++j;
          const auto it =
              cfg.labelIndex.find(inst.rest.substr(start, j - start));
          if (it != cfg.labelIndex.end()) {
            addEdge(static_cast<int>(i), it->second);
          }
          pos = j;
        } else {
          pos = at + 6;
        }
      }
    }
  }
  if (n > 0) {
    std::vector<int> queue = {0};
    cfg.reachable[0] = true;
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      for (const int s : cfg.succ[static_cast<std::size_t>(queue[qi])]) {
        if (!cfg.reachable[static_cast<std::size_t>(s)]) {
          cfg.reachable[static_cast<std::size_t>(s)] = true;
          queue.push_back(s);
        }
      }
    }
  }
  return cfg;
}

// load/store 的指针操作数名；其它指令返回空串
std::string ptrOfLoadStore(const Inst& inst) {
  if (inst.opcode != "load" && inst.opcode != "store") return "";
  const auto parts = splitByComma(inst.rest);
  if (parts.size() != 2) return "";
  const std::string p = trim(parts[1]);
  if (!startsWith(p, "ptr ")) return "";
  return trim(p.substr(4));
}

struct GlobalInfo {
  std::unordered_map<std::string, std::string> type;
  std::unordered_map<std::string, int> owner;  // 可提升到哪个函数；-1 表示不可提升
};

GlobalInfo analyzeGlobals(const Module& module) {
  GlobalInfo info;
  for (const auto& line : module.prelude) {
    const std::string t = trim(line);
    if (!startsWith(t, "@g.")) continue;
    const std::size_t eq = t.find(" = ");
    if (eq == std::string::npos) continue;
    const std::string name = trim(t.substr(0, eq));
    const std::string rest = t.substr(eq + 3);
    const std::size_t g = rest.find("internal global ");
    if (g == std::string::npos) continue;
    std::size_t start = g + 16;
    while (start < rest.size() && isSpaceChar(rest[start])) ++start;
    std::size_t end = start;
    while (end < rest.size() && !isSpaceChar(rest[end])) ++end;
    info.type[name] = rest.substr(start, end - start);
    info.owner[name] = -1;
  }
  if (info.type.empty()) return info;

  std::unordered_map<std::string, std::set<int>> funcUse;
  std::set<std::string> escaped;
  for (std::size_t fi = 0; fi < module.funcs.size(); ++fi) {
    for (const auto& block : module.funcs[fi].blocks) {
      for (const auto& inst : block.insts) {
        if (inst.removed) continue;
        const std::string ptr = ptrOfLoadStore(inst);
        for (const auto& tok : collectTokens(inst.rest)) {
          if (info.type.find(tok) == info.type.end()) continue;
          funcUse[tok].insert(static_cast<int>(fi));
          if (tok != ptr) escaped.insert(tok);  // 被当值使用/取地址 → 不可提升
        }
      }
    }
  }
  for (auto& kv : info.type) {
    const std::string& name = kv.first;
    if (escaped.count(name)) continue;
    const auto f = funcUse.find(name);
    if (f != funcUse.end() && f->second.size() == 1) {
      info.owner[name] = *f->second.begin();
    }
  }
  return info;
}

int mem2regFunction(Func& fn, int fnIndex, const GlobalInfo& globals) {
  const Cfg cfg = buildCfg(fn);
  const std::size_t nb = fn.blocks.size();
  if (nb == 0) return 0;

  struct Cand {
    std::string name;
    std::string type;
    std::set<int> defBlocks;
  };

  int maxTemp = -1;
  for (const auto& block : fn.blocks) {
    for (const auto& inst : block.insts) {
      if (inst.result.size() > 2 && inst.result[0] == '%' &&
          inst.result[1] == 't') {
        const std::string digits = inst.result.substr(2);
        bool allDigits = !digits.empty();
        for (const char c : digits) {
          if (std::isdigit(static_cast<unsigned char>(c)) == 0) allDigits = false;
        }
        if (allDigits) maxTemp = std::max(maxTemp, std::stoi(digits));
      }
    }
  }
  int nextTemp = maxTemp + 1;
  const auto newTemp = [&]() { return "%t" + std::to_string(nextTemp++); };

  std::unordered_map<std::string, std::string> candType;
  for (const auto& block : fn.blocks) {
    for (const auto& inst : block.insts) {
      if (inst.opcode == "alloca" && !inst.result.empty()) {
        candType[inst.result] = trim(inst.rest);
      }
    }
  }
  for (const auto& kv : globals.type) {
    const auto owner = globals.owner.find(kv.first);
    if (owner != globals.owner.end() && owner->second == fnIndex) {
      candType[kv.first] = kv.second;
    }
  }
  if (candType.empty()) return 0;

  std::unordered_map<std::string, int> ptrUses;
  std::set<std::string> escaped;
  std::set<std::string> useInUnreachable;
  std::unordered_map<std::string, std::set<int>> defBlocks;
  for (std::size_t bi = 0; bi < nb; ++bi) {
    for (const auto& inst : fn.blocks[bi].insts) {
      if (inst.removed) continue;
      const std::string ptr = ptrOfLoadStore(inst);
      for (const auto& tok : collectTokens(inst.rest)) {
        if (candType.find(tok) == candType.end()) continue;
        if (tok == ptr) {
          ptrUses[tok]++;
          if (!cfg.reachable[bi]) useInUnreachable.insert(tok);
          if (inst.opcode == "store" && cfg.reachable[bi]) {
            defBlocks[tok].insert(static_cast<int>(bi));
          }
        } else {
          escaped.insert(tok);
        }
      }
    }
  }

  std::vector<Cand> vars;
  for (const auto& kv : candType) {
    const std::string& name = kv.first;
    if (escaped.count(name) || useInUnreachable.count(name)) continue;
    if (ptrUses[name] == 0 || defBlocks[name].empty()) continue;
    Cand c;
    c.name = name;
    c.type = kv.second;
    c.defBlocks = defBlocks[name];
    vars.push_back(std::move(c));
  }
  if (vars.empty()) return 0;
  std::sort(vars.begin(), vars.end(),
            [](const Cand& a, const Cand& b) { return a.name < b.name; });

  // 支配集合 / idom
  std::vector<std::set<int>> dom(nb);
  std::set<int> allReachable;
  for (std::size_t i = 0; i < nb; ++i) {
    if (cfg.reachable[i]) allReachable.insert(static_cast<int>(i));
  }
  for (std::size_t i = 0; i < nb; ++i) {
    if (!cfg.reachable[i]) continue;
    if (i == 0) dom[i] = {0};
    else dom[i] = allReachable;
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t i = 1; i < nb; ++i) {
      if (!cfg.reachable[i]) continue;
      std::set<int> newDom;
      bool first = true;
      for (const int p : cfg.pred[i]) {
        if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
        if (first) {
          newDom = dom[static_cast<std::size_t>(p)];
          first = false;
        } else {
          std::set<int> inter;
          for (const int x : newDom) {
            if (dom[static_cast<std::size_t>(p)].count(x)) inter.insert(x);
          }
          newDom = std::move(inter);
        }
      }
      newDom.insert(static_cast<int>(i));
      if (newDom != dom[i]) {
        dom[i] = std::move(newDom);
        changed = true;
      }
    }
  }
  std::vector<int> idom(nb, -1);
  for (std::size_t i = 1; i < nb; ++i) {
    if (!cfg.reachable[i]) continue;
    int best = -1;
    std::size_t bestSize = 0;
    for (const int d : dom[i]) {
      if (d == static_cast<int>(i)) continue;
      const std::size_t sz = dom[static_cast<std::size_t>(d)].size();
      if (best == -1 || sz > bestSize) {
        best = d;
        bestSize = sz;
      }
    }
    idom[i] = best;
  }

  // 支配边界
  std::vector<std::set<int>> df(nb);
  for (std::size_t b = 0; b < nb; ++b) {
    if (!cfg.reachable[b] || idom[b] == -1) continue;
    std::vector<int> reachablePreds;
    for (const int p : cfg.pred[b]) {
      if (cfg.reachable[static_cast<std::size_t>(p)]) reachablePreds.push_back(p);
    }
    if (reachablePreds.size() < 2) continue;
    for (const int p : reachablePreds) {
      int runner = p;
      while (runner != -1 && runner != idom[b]) {
        df[static_cast<std::size_t>(runner)].insert(static_cast<int>(b));
        runner = idom[static_cast<std::size_t>(runner)];
      }
    }
  }

  // 迭代支配边界插入 phi
  struct PhiInfo {
    int block = -1;
    int var = -1;
    std::string result;
    std::vector<std::pair<std::string, std::string>> incoming;
  };
  std::vector<PhiInfo> phis;
  std::vector<std::vector<int>> phisAtBlock(nb);
  for (std::size_t vi = 0; vi < vars.size(); ++vi) {
    std::vector<int> worklist(vars[vi].defBlocks.begin(),
                              vars[vi].defBlocks.end());
    std::set<int> hasPhi;
    while (!worklist.empty()) {
      const int b = worklist.back();
      worklist.pop_back();
      if (b < 0 || !cfg.reachable[static_cast<std::size_t>(b)]) continue;
      for (const int d : df[static_cast<std::size_t>(b)]) {
        if (hasPhi.count(d)) continue;
        hasPhi.insert(d);
        PhiInfo p;
        p.block = d;
        p.var = static_cast<int>(vi);
        p.result = newTemp();
        const int idx = static_cast<int>(phis.size());
        phis.push_back(p);
        phisAtBlock[static_cast<std::size_t>(d)].push_back(idx);
        if (vars[vi].defBlocks.count(d) == 0) worklist.push_back(d);
      }
    }
  }

  std::vector<std::size_t> phiPrefix(nb, 0);
  for (std::size_t bi = 0; bi < nb; ++bi) {
    const auto& list = phisAtBlock[bi];
    for (std::size_t k = 0; k < list.size(); ++k) {
      Inst inst;
      inst.result = phis[static_cast<std::size_t>(list[k])].result;
      inst.opcode = "phi";
      fn.blocks[bi].insts.insert(
          fn.blocks[bi].insts.begin() + static_cast<std::ptrdiff_t>(k), inst);
    }
    phiPrefix[bi] = list.size();
  }

  std::unordered_map<std::string, int> varIndex;
  for (std::size_t i = 0; i < vars.size(); ++i) {
    varIndex[vars[i].name] = static_cast<int>(i);
  }
  const auto defaultForType = [](const std::string& type) {
    return type == "i1" ? std::string("false") : std::string("0.0");
  };

  std::vector<std::vector<std::string>> stacks(vars.size());
  std::unordered_map<std::string, std::string> loadSubst;
  const auto resolveValue = [&](std::string v) {
    for (int step = 0; step < 8; ++step) {
      const auto it = loadSubst.find(v);
      if (it == loadSubst.end()) break;
      v = it->second;
    }
    return v;
  };
  const auto applySubst = [&](std::string& rest) {
    for (const auto& kv : loadSubst) {
      rest = replaceToken(rest, kv.first, kv.second);
    }
  };
  std::vector<std::vector<int>> domChildren(nb);
  for (std::size_t i = 1; i < nb; ++i) {
    if (cfg.reachable[i] && idom[i] >= 0) {
      domChildren[static_cast<std::size_t>(idom[i])].push_back(static_cast<int>(i));
    }
  }

  std::function<void(int)> dfs;
  dfs = [&](int b) {
    std::vector<std::size_t> saved(vars.size());
    for (std::size_t vi = 0; vi < vars.size(); ++vi) {
      saved[vi] = stacks[vi].size();
    }

    for (const int phiIdx : phisAtBlock[static_cast<std::size_t>(b)]) {
      const PhiInfo& p = phis[static_cast<std::size_t>(phiIdx)];
      stacks[static_cast<std::size_t>(p.var)].push_back(p.result);
    }

    Block& block = fn.blocks[static_cast<std::size_t>(b)];
    for (std::size_t ii = phiPrefix[static_cast<std::size_t>(b)];
         ii < block.insts.size(); ++ii) {
      Inst& inst = block.insts[ii];
      if (inst.removed) continue;
      const std::string ptr = ptrOfLoadStore(inst);
      if (inst.opcode == "load" && !ptr.empty() &&
          varIndex.find(ptr) != varIndex.end()) {
        const int vi = varIndex[ptr];
        const std::size_t uvi = static_cast<std::size_t>(vi);
        const std::string current =
            stacks[uvi].empty() ? defaultForType(vars[uvi].type)
                                : resolveValue(stacks[uvi].back());
        loadSubst[inst.result] = current;
        inst.removed = true;
        continue;
      }
      if (inst.opcode == "store" && !ptr.empty() &&
          varIndex.find(ptr) != varIndex.end()) {
        const int vi = varIndex[ptr];
        const auto parts = splitByComma(inst.rest);
        const std::string value =
            parts.empty() ? "" : resolveValue(stripAnyType(parts[0]));
        stacks[static_cast<std::size_t>(vi)].push_back(value);
        inst.removed = true;
        continue;
      }
      applySubst(inst.rest);
    }

    for (const int s : cfg.succ[static_cast<std::size_t>(b)]) {
      if (!cfg.reachable[static_cast<std::size_t>(s)]) continue;
      for (const int phiIdx : phisAtBlock[static_cast<std::size_t>(s)]) {
        PhiInfo& p = phis[static_cast<std::size_t>(phiIdx)];
        const std::size_t uvi = static_cast<std::size_t>(p.var);
        const std::string value =
            stacks[uvi].empty() ? defaultForType(vars[uvi].type)
                                : resolveValue(stacks[uvi].back());
        p.incoming.emplace_back(value, block.label);
      }
    }

    for (const int child : domChildren[static_cast<std::size_t>(b)]) {
      dfs(child);
    }
    for (std::size_t vi = 0; vi < vars.size(); ++vi) {
      while (stacks[vi].size() > saved[vi]) stacks[vi].pop_back();
    }
  };
  if (cfg.reachable[0]) dfs(0);

  // 组装 phi 指令文本；为不可达前驱补齐入边
  for (std::size_t bi = 0; bi < nb; ++bi) {
    const auto& list = phisAtBlock[bi];
    for (std::size_t k = 0; k < list.size(); ++k) {
      PhiInfo& p = phis[static_cast<std::size_t>(list[k])];
      const std::string& type = vars[static_cast<std::size_t>(p.var)].type;
      for (const int pred : cfg.pred[static_cast<std::size_t>(p.block)]) {
        const std::string predLabel =
            fn.blocks[static_cast<std::size_t>(pred)].label;
        bool found = false;
        for (const auto& kv : p.incoming) {
          if (kv.second == predLabel) {
            found = true;
            break;
          }
        }
        if (!found) p.incoming.emplace_back(defaultForType(type), predLabel);
      }
      std::ostringstream rest;
      rest << type << " ";
      for (std::size_t i = 0; i < p.incoming.size(); ++i) {
        if (i > 0) rest << ", ";
        rest << "[ " << p.incoming[i].first << ", %" << p.incoming[i].second
             << " ]";
      }
      Inst& phiInst = fn.blocks[bi].insts[k];
      phiInst.rest = rest.str();
      if (p.incoming.empty()) phiInst.removed = true;
    }
  }

  // 替换已删除 load 结果的所有剩余使用
  for (auto& block : fn.blocks) {
    for (auto& inst : block.insts) {
      if (!inst.removed) applySubst(inst.rest);
    }
  }
  // 删除被提升的 alloca
  for (auto& block : fn.blocks) {
    for (auto& inst : block.insts) {
      if (inst.opcode == "alloca" && !inst.result.empty() &&
          varIndex.find(inst.result) != varIndex.end()) {
        inst.removed = true;
      }
    }
  }
  return static_cast<int>(vars.size());
}

// 跨块常量传播：在 CFG / SSA 上做全局常量格不动点迭代
int propagateConstants(Func& fn) {
  int folded = 0;
  std::unordered_map<std::string, Constant> known;
  std::set<std::string> over;

  bool changed = true;
  for (int iter = 0; iter < 64 && changed; ++iter) {
    changed = false;
    for (const auto& block : fn.blocks) {
      for (const auto& inst : block.insts) {
        if (inst.removed || inst.result.empty()) continue;
        if (known.count(inst.result) || over.count(inst.result)) continue;

        bool isConst = false;
        bool pending = false;
        bool conflict = false;
        Constant out;
        const std::string& op = inst.opcode;

        const auto operandState = [&](const std::string& raw,
                                      Constant& c) -> int {
          const std::string t = trim(raw);
          if (t.empty()) return -1;
          if (t[0] == '%') {
            const auto k = known.find(t);
            if (k != known.end()) {
              c = k->second;
              return 1;
            }
            if (over.count(t)) return -1;
            return 0;
          }
          const Constant v = parseValueConstant(stripAnyType(t));
          if (v.kind != Constant::Kind::None) {
            c = v;
            return 1;
          }
          return -1;
        };

        if (op == "phi") {
          const auto pairs = parsePhiOperands(inst.rest);
          if (!pairs.empty()) {
            bool have = false;
            bool wait = false;
            Constant first;
            for (const auto& pr : pairs) {
              const std::string val = trim(pr.first);
              if (val.empty()) continue;
              Constant c;
              const int st = operandState(val, c);
              if (st == 0) {
                wait = true;
                break;
              }
              if (st < 0) {
                conflict = true;
                break;
              }
              if (!have) {
                first = c;
                have = true;
              } else if (c.kind != first.kind ||
                         constantText(c) != constantText(first)) {
                conflict = true;
                break;
              }
            }
            if (!wait && !conflict && have) {
              out = first;
              isConst = true;
            }
            pending = wait;
          } else {
            pending = true;
          }
        } else if (op == "fadd" || op == "fsub" || op == "fmul" ||
                   op == "fdiv" || op == "frem" || op == "fneg" ||
                   op == "fcmp" || op == "icmp" || op == "xor" ||
                   op == "select") {
          bool wait = false;
          std::vector<Constant> vals;
          const auto need = [&](const std::string& raw) {
            Constant c;
            const int st = operandState(raw, c);
            if (st == 0) wait = true;
            else if (st < 0) conflict = true;
            else vals.push_back(c);
          };

          if (op == "fadd" || op == "fsub" || op == "fmul" || op == "fdiv" ||
              op == "frem") {
            const auto parts = splitByComma(inst.rest);
            if (parts.size() != 2) conflict = true;
            else {
              need(stripAnyType(parts[0]));
              if (!wait && !conflict) need(parts[1]);
            }
            if (!wait && !conflict) {
              if (vals.size() == 2 && vals[0].kind == Constant::Kind::Double &&
                  vals[1].kind == Constant::Kind::Double) {
                const double a = vals[0].num;
                const double b = vals[1].num;
                if ((op == "fdiv" || op == "frem") && b == 0.0) {
                  conflict = true;
                } else {
                  double r = 0.0;
                  if (op == "fadd") r = a + b;
                  else if (op == "fsub") r = a - b;
                  else if (op == "fmul") r = a * b;
                  else if (op == "fdiv") r = a / b;
                  else r = std::fmod(a, b);
                  if (std::isfinite(r)) {
                    out.kind = Constant::Kind::Double;
                    out.num = r;
                    isConst = true;
                  } else {
                    conflict = true;
                  }
                }
              } else {
                conflict = true;
              }
            }
          } else if (op == "fneg") {
            need(inst.rest);
            if (!wait && !conflict) {
              if (vals.size() == 1 && vals[0].kind == Constant::Kind::Double) {
                out.kind = Constant::Kind::Double;
                out.num = -vals[0].num;
                isConst = true;
              } else {
                conflict = true;
              }
            }
          } else if (op == "fcmp" || op == "icmp") {
            const std::size_t sp = inst.rest.find(' ');
            if (sp == std::string::npos) {
              conflict = true;
            } else {
              const std::string pred = inst.rest.substr(0, sp);
              const auto parts = splitByComma(inst.rest.substr(sp + 1));
              if (parts.size() != 2) conflict = true;
              else {
                need(stripAnyType(parts[0]));
                if (!wait && !conflict) need(parts[1]);
              }
              if (!wait && !conflict && vals.size() == 2) {
                bool ok = false;
                bool r = false;
                if (vals[0].kind == Constant::Kind::Double &&
                    vals[1].kind == Constant::Kind::Double) {
                  ok = true;
                  if (pred == "oeq") r = vals[0].num == vals[1].num;
                  else if (pred == "one") r = vals[0].num != vals[1].num;
                  else if (pred == "olt") r = vals[0].num < vals[1].num;
                  else if (pred == "ole") r = vals[0].num <= vals[1].num;
                  else if (pred == "ogt") r = vals[0].num > vals[1].num;
                  else if (pred == "oge") r = vals[0].num >= vals[1].num;
                  else ok = false;
                } else if (vals[0].kind == Constant::Kind::Bool &&
                           vals[1].kind == Constant::Kind::Bool) {
                  ok = true;
                  if (pred == "eq") r = vals[0].flag == vals[1].flag;
                  else if (pred == "ne") r = vals[0].flag != vals[1].flag;
                  else ok = false;
                }
                if (ok) {
                  out.kind = Constant::Kind::Bool;
                  out.flag = r;
                  isConst = true;
                } else {
                  conflict = true;
                }
              }
            }
          } else if (op == "xor") {
            const auto parts = splitByComma(inst.rest);
            if (parts.size() != 2) conflict = true;
            else {
              need(stripAnyType(parts[0]));
              if (!wait && !conflict) need(parts[1]);
            }
            if (!wait && !conflict) {
              if (vals.size() == 2 && vals[0].kind == Constant::Kind::Bool &&
                  vals[1].kind == Constant::Kind::Bool) {
                out.kind = Constant::Kind::Bool;
                out.flag = vals[0].flag != vals[1].flag;
                isConst = true;
              } else {
                conflict = true;
              }
            }
          } else if (op == "select") {
            const auto parts = splitByComma(inst.rest);
            if (parts.size() != 3) {
              conflict = true;
            } else {
              Constant cond;
              const int st = operandState(stripAnyType(parts[0]), cond);
              if (st == 0) wait = true;
              else if (st < 0 || cond.kind != Constant::Kind::Bool) {
                conflict = true;
              } else {
                const Constant chosen = parseValueConstant(
                    stripAnyType(cond.flag ? parts[1] : parts[2]));
                if (chosen.kind == Constant::Kind::None) conflict = true;
                else {
                  out = chosen;
                  isConst = true;
                }
              }
            }
          }

          pending = wait;
        } else {
          // load / call / 其它不可折叠指令
          conflict = true;
        }

        if (isConst) {
          known[inst.result] = out;
          changed = true;
        } else if (conflict || !pending) {
          if (over.insert(inst.result).second) changed = true;
        }
      }
    }
  }

  // 用全局已知常量替换所有使用，并删除产生常量的纯指令
  if (!known.empty()) {
    for (auto& block : fn.blocks) {
      for (auto& inst : block.insts) {
        if (inst.removed) continue;
        if (!inst.result.empty() && known.count(inst.result) != 0 &&
            isPureOpcode(inst.opcode)) {
          inst.removed = true;
          ++folded;
          continue;
        }
        for (const auto& kv : known) {
          inst.rest =
              replaceToken(inst.rest, kv.first, constantText(kv.second));
        }
        if (inst.opcode == "br" && startsWith(inst.rest, "i1 ")) {
          const auto parts = splitByComma(inst.rest);
          if (parts.size() == 3) {
            const Constant cond = parseValueConstant(stripAnyType(parts[0]));
            if (cond.kind == Constant::Kind::Bool) {
              const std::string chosen = trim(cond.flag ? parts[1] : parts[2]);
              if (startsWith(chosen, "label ")) {
                const std::string target = trim(chosen.substr(6));
                if (!target.empty() && target[0] == '%') {
                  inst.rest = "label " + target;
                  ++folded;
                }
              }
            }
          }
        }
      }
    }
  }
  return folded;
}

// ---------- SimplifyCFG：删除不可达块并修正 phi 前驱 ----------

bool labelOfBranchTarget(const std::string& part, std::string& outLabel);

int simplifyCfgFunction(Func& fn) {
  int removedBlocks = 0;
  bool outerChanged = true;
  while (outerChanged && fn.blocks.size() > 1) {
    outerChanged = false;
    const Cfg cfg = buildCfg(fn);
    if (!cfg.reachable[0]) break;

    // 1) phi 只保留当前 CFG 中仍然可达的前驱入边
    for (std::size_t bi = 0; bi < fn.blocks.size(); ++bi) {
      if (!cfg.reachable[bi]) continue;
      std::set<std::string> predLabels;
      for (const int p : cfg.pred[bi]) {
        if (cfg.reachable[static_cast<std::size_t>(p)]) {
          predLabels.insert(fn.blocks[static_cast<std::size_t>(p)].label);
        }
      }
      for (auto& inst : fn.blocks[bi].insts) {
        if (inst.removed || inst.opcode != "phi") continue;
        const auto pairs = parsePhiOperands(inst.rest);
        if (pairs.empty()) continue;
        const std::size_t sp = inst.rest.find(' ');
        const std::string type =
            sp == std::string::npos ? "" : inst.rest.substr(0, sp);
        bool phiChanged = false;
        std::vector<std::pair<std::string, std::string>> kept;
        for (const auto& pr : pairs) {
          const std::string predRaw = trim(pr.second);
          const std::string pred = (!predRaw.empty() && predRaw[0] == '%')
                                       ? predRaw.substr(1)
                                       : predRaw;
          if (predLabels.count(pred) == 0) {
            phiChanged = true;
            continue;
          }
          kept.push_back(pr);
        }
        if (!phiChanged) continue;
        if (kept.empty()) {
          inst.removed = true;
          outerChanged = true;
          continue;
        }
        std::ostringstream rest;
        rest << type << " ";
        for (std::size_t k = 0; k < kept.size(); ++k) {
          if (k > 0) rest << ", ";
          rest << "[ " << kept[k].first << ", " << kept[k].second << " ]";
        }
        inst.rest = rest.str();
        outerChanged = true;
      }
    }

    // 2) 删除不可达基本块
    std::set<int> dead;
    for (std::size_t i = 0; i < fn.blocks.size(); ++i) {
      if (!cfg.reachable[i]) dead.insert(static_cast<int>(i));
    }
    if (!dead.empty()) {
      std::vector<Block> keptBlocks;
      for (std::size_t i = 0; i < fn.blocks.size(); ++i) {
        if (dead.count(static_cast<int>(i)) != 0) {
          ++removedBlocks;
          continue;
        }
        keptBlocks.push_back(std::move(fn.blocks[i]));
      }
      fn.blocks = std::move(keptBlocks);
      outerChanged = true;
    }

    // 3) 合并单前驱且前驱无条件跳转到它的块（无 phi 的空/直通块）
    if (fn.blocks.size() > 1) {
      const Cfg cfg2 = buildCfg(fn);
      bool merged = false;
      for (std::size_t b = 1; b < fn.blocks.size() && !merged; ++b) {
        if (!cfg2.reachable[b]) continue;
        bool hasPhi = false;
        for (const auto& inst : fn.blocks[b].insts) {
          if (!inst.removed && inst.opcode == "phi") hasPhi = true;
        }
        if (hasPhi) continue;
        std::vector<int> rp;
        for (const int p : cfg2.pred[b]) {
          if (cfg2.reachable[static_cast<std::size_t>(p)]) rp.push_back(p);
        }
        if (rp.size() != 1) continue;
        const int p = rp[0];
        if (p == static_cast<int>(b)) continue;
        Inst* term = nullptr;
        for (auto& inst : fn.blocks[static_cast<std::size_t>(p)].insts) {
          if (!inst.removed && inst.opcode == "br") term = &inst;
        }
        if (term == nullptr) continue;
        std::string target;
        if (!labelOfBranchTarget(term->rest, target) ||
            target != fn.blocks[b].label) {
          continue;
        }
        bool backToP = false;
        for (const int s : cfg2.succ[b]) {
          if (s == p) backToP = true;
        }
        if (backToP) continue;
        const std::string bLabel = fn.blocks[b].label;
        const std::string pLabel = fn.blocks[static_cast<std::size_t>(p)].label;
        term->removed = true;
        for (auto& inst : fn.blocks[b].insts) {
          if (!inst.removed) {
            fn.blocks[static_cast<std::size_t>(p)].insts.push_back(std::move(inst));
          }
        }
        fn.blocks.erase(fn.blocks.begin() + static_cast<std::ptrdiff_t>(b));
        ++removedBlocks;
        for (auto& block : fn.blocks) {
          for (auto& inst : block.insts) {
            if (!inst.removed) {
              inst.rest = replaceToken(inst.rest, "%" + bLabel, "%" + pLabel);
            }
          }
        }
        merged = true;
        outerChanged = true;
      }
      if (merged) continue;
    }
  }
  return removedBlocks;
}

// ---------- 标量演化（SCEV）分析与循环完全展开 ----------

struct DomInfo {
  std::vector<std::set<int>> dom;
};

DomInfo computeDom(const Cfg& cfg, std::size_t nb) {
  DomInfo info;
  info.dom.resize(nb);
  std::set<int> all;
  for (std::size_t i = 0; i < nb; ++i) {
    if (cfg.reachable[i]) all.insert(static_cast<int>(i));
  }
  for (std::size_t i = 0; i < nb; ++i) {
    if (!cfg.reachable[i]) continue;
    if (i == 0) info.dom[i] = {0};
    else info.dom[i] = all;
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t i = 1; i < nb; ++i) {
      if (!cfg.reachable[i]) continue;
      std::set<int> nd;
      bool first = true;
      for (const int p : cfg.pred[i]) {
        if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
        if (first) {
          nd = info.dom[static_cast<std::size_t>(p)];
          first = false;
        } else {
          std::set<int> inter;
          for (const int x : nd) {
            if (info.dom[static_cast<std::size_t>(p)].count(x)) inter.insert(x);
          }
          nd = std::move(inter);
        }
      }
      nd.insert(static_cast<int>(i));
      if (nd != info.dom[i]) {
        info.dom[i] = std::move(nd);
        changed = true;
      }
    }
  }
  return info;
}

struct LoopPlan {
  int header = -1;
  int latch = -1;
  int body = -1;
  int exitBlock = -1;
  int preheaderBlock = -1;
  std::set<int> blocks;
  std::string preheaderLabel;
  std::string latchLabel;
  std::string exitLabel;
  std::string bodyLabel;
  struct PhiEntry {
    std::string result;
    std::string initVal;
    std::string backVal;
  };
  std::vector<PhiEntry> phis;
  int tripCount = 0;
};

bool labelOfBranchTarget(const std::string& part, std::string& outLabel) {
  const std::string t = trim(part);
  if (!startsWith(t, "label ")) return false;
  const std::string name = trim(t.substr(6));
  if (name.empty() || name[0] != '%') return false;
  std::size_t end = 1;
  while (end < name.size() && isTokenChar(name[end])) ++end;
  if (end == 1) return false;
  outLabel = name.substr(1, end - 1);
  return true;
}

bool evalDoubleCmp(const std::string& pred, double a, double b) {
  if (pred == "olt") return a < b;
  if (pred == "ole") return a <= b;
  if (pred == "ogt") return a > b;
  if (pred == "oge") return a >= b;
  if (pred == "oeq") return a == b;
  if (pred == "one") return a != b;
  return false;
}

// 识别可数循环：header 单条件分支、phi 归纳变量、步长为常量、循环体单出口
bool analyzeLoop(const Func& fn, const Cfg& cfg, const DomInfo& dom,
                 LoopPlan& plan) {
  const std::size_t nb = fn.blocks.size();
  for (std::size_t li = 1; li < nb; ++li) {
    if (!cfg.reachable[li]) continue;
    for (const int hi : cfg.succ[li]) {
      const std::size_t h = static_cast<std::size_t>(hi);
      if (hi == static_cast<int>(li) || !cfg.reachable[h]) continue;
      if (dom.dom[li].count(hi) == 0) continue;  // 回边 L -> H 要求 H 支配 L

      // header 必须有两个前驱：preheader 与 latch
      std::vector<int> hPreds;
      for (const int p : cfg.pred[h]) {
        if (cfg.reachable[static_cast<std::size_t>(p)]) hPreds.push_back(p);
      }
      if (hPreds.size() != 2) continue;
      int pre = -1;
      for (const int p : hPreds) {
        if (p != static_cast<int>(li)) pre = p;
      }
      if (pre == -1) continue;

      // 自然循环块集合：从 latch 逆向收集（不越过 H）
      std::set<int> loopSet;
      loopSet.insert(hi);
      std::vector<int> stack = {static_cast<int>(li)};
      while (!stack.empty()) {
        const int b = stack.back();
        stack.pop_back();
        if (b != hi) loopSet.insert(b);
        for (const int p : cfg.pred[static_cast<std::size_t>(b)]) {
          if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
          if (p != hi && loopSet.count(p) == 0) stack.push_back(p);
        }
      }
      if (loopSet.count(pre) != 0) continue;  // preheader 不能进循环

      // header 终止指令：br i1 cond, label body, label exit
      const Inst* hbr = nullptr;
      for (const auto& inst : fn.blocks[h].insts) {
        if (!inst.removed && inst.opcode == "br") hbr = &inst;
      }
      if (hbr == nullptr || !startsWith(hbr->rest, "i1 ")) continue;
      const auto hParts = splitByComma(hbr->rest);
      if (hParts.size() != 3) continue;
      std::string t1;
      std::string t2;
      if (!labelOfBranchTarget(hParts[1], t1) ||
          !labelOfBranchTarget(hParts[2], t2)) {
        continue;
      }
      const auto it1 = cfg.labelIndex.find(t1);
      const auto it2 = cfg.labelIndex.find(t2);
      if (it1 == cfg.labelIndex.end() || it2 == cfg.labelIndex.end()) continue;
      const int b1 = it1->second;
      const int b2 = it2->second;
      int bodyIdx = -1;
      int exitIdx = -1;
      if (loopSet.count(b1) != 0 && loopSet.count(b2) == 0) {
        bodyIdx = b1;
        exitIdx = b2;
      } else if (loopSet.count(b2) != 0 && loopSet.count(b1) == 0) {
        bodyIdx = b2;
        exitIdx = b1;
      } else {
        continue;
      }

      // 非 header 循环块只能跳到循环内；latch 唯一且最后无条件跳回 header
      bool bad = false;
      int backEdges = 0;
      for (const int b : loopSet) {
        const std::size_t ub = static_cast<std::size_t>(b);
        const Inst* br = nullptr;
        for (const auto& inst : fn.blocks[ub].insts) {
          if (inst.removed) continue;
          if (inst.opcode == "ret") bad = true;
          if (inst.opcode == "br") br = &inst;
        }
        if (bad) break;
        if (br == nullptr) {
          bad = true;
          break;
        }
        std::size_t pos = 0;
        while (true) {
          const std::size_t at = br->rest.find("label ", pos);
          if (at == std::string::npos) break;
          std::string targetLabel;
          if (!labelOfBranchTarget(br->rest.substr(at), targetLabel)) {
            pos = at + 6;
            continue;
          }
          const auto it = cfg.labelIndex.find(targetLabel);
          if (it == cfg.labelIndex.end()) {
            bad = true;
            break;
          }
          const int target = it->second;
          if (b != hi) {
            if (target == hi) {
              ++backEdges;
              if (b != static_cast<int>(li)) bad = true;
            } else if (loopSet.count(target) == 0) {
              bad = true;  // 非 header 不能有出口
            }
          }
          pos = at + 6;
        }
        if (bad) break;
      }
      if (bad || backEdges != 1) continue;
      // latch 必须是无条件跳回 header 的最后 br
      {
        const Inst* lbr = nullptr;
        for (const auto& inst : fn.blocks[static_cast<std::size_t>(li)].insts) {
          if (!inst.removed && inst.opcode == "br") lbr = &inst;
        }
        if (lbr == nullptr || !startsWith(lbr->rest, "label ")) continue;
        std::string target;
        if (!labelOfBranchTarget(lbr->rest, target) || target != fn.blocks[h].label) {
          continue;
        }
      }
      // 循环内无其它回边（避免嵌套循环）
      bool nested = false;
      for (const int b : loopSet) {
        if (b == hi) continue;
        for (const int s : cfg.succ[static_cast<std::size_t>(b)]) {
          if (s != hi && s >= 0 &&
              dom.dom[static_cast<std::size_t>(b)].count(s) != 0) {
            nested = true;
          }
        }
      }
      if (nested) continue;
      // 循环外块中不能有引用循环标签的 phi（展开后前驱数变化）
      bool outsidePhi = false;
      for (std::size_t bi = 0; bi < nb; ++bi) {
        if (loopSet.count(static_cast<int>(bi))) continue;
        for (const auto& inst : fn.blocks[bi].insts) {
          if (inst.removed || inst.opcode != "phi") continue;
          for (const auto& tok : collectTokens(inst.rest)) {
            if (tok.empty() || tok[0] != '%') continue;
            const auto it = cfg.labelIndex.find(tok.substr(1));
            if (it != cfg.labelIndex.end() && loopSet.count(it->second) != 0) {
              outsidePhi = true;
            }
          }
        }
      }
      if (outsidePhi) continue;

      // header 的 phi 必须全部位于开头且各有两个入边（preheader + latch）
      std::vector<LoopPlan::PhiEntry> phiEntries;
      bool phiBad = false;
      bool seenNonPhi = false;
      for (const auto& inst : fn.blocks[h].insts) {
        if (inst.removed) continue;
        if (inst.opcode != "phi") {
          seenNonPhi = true;
          continue;
        }
        if (seenNonPhi) {
          phiBad = true;
          break;
        }
        const auto pairs = parsePhiOperands(inst.rest);
        std::string initVal;
        std::string backVal;
        bool haveInit = false;
        bool haveBack = false;
        for (const auto& pr : pairs) {
          const std::string predRaw = trim(pr.second);
          const std::string pred = (!predRaw.empty() && predRaw[0] == '%')
                                       ? predRaw.substr(1)
                                       : predRaw;
          if (pred == fn.blocks[h].label) {
            phiBad = true;
            break;
          }
          if (pred == fn.blocks[h].label) continue;
          if (pred == fn.blocks[static_cast<std::size_t>(pre)].label) {
            initVal = trim(pr.first);
            haveInit = true;
          } else if (pred == fn.blocks[static_cast<std::size_t>(li)].label) {
            backVal = trim(pr.first);
            haveBack = true;
          }
        }
        if (phiBad || !haveInit || !haveBack) {
          phiBad = true;
          break;
        }
        phiEntries.push_back({inst.result, initVal, backVal});
      }
      if (phiBad) continue;

      // 找归纳变量：backVal = fadd(iv, const) 或 fsub(iv, const)
      std::string ivName;
      double step = 0.0;
      bool ivFound = false;
      for (const auto& pe : phiEntries) {
        if (pe.backVal.empty() || pe.backVal[0] != '%') continue;
        const Inst* defInst = nullptr;
        for (const int b : loopSet) {
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (!inst.removed && inst.result == pe.backVal) defInst = &inst;
          }
        }
        if (defInst == nullptr) continue;
        if (defInst->opcode != "fadd" && defInst->opcode != "fsub") continue;
        const auto parts = splitByComma(defInst->rest);
        if (parts.size() != 2) continue;
        const std::string a = stripAnyType(parts[0]);
        const std::string b = trim(parts[1]);
        double c = 0.0;
        bool ok = false;
        double candStep = 0.0;
        if (a == pe.result && parseDoubleLiteral(b, c)) {
          candStep = (defInst->opcode == "fadd") ? c : -c;
          ok = true;
        } else if (defInst->opcode == "fadd" && b == pe.result &&
                   parseDoubleLiteral(a, c)) {
          candStep = c;
          ok = true;
        }
        if (!ok || candStep == 0.0) continue;
        ivName = pe.result;
        step = candStep;
        ivFound = true;
        break;
      }
      if (!ivFound) continue;

      // 找条件：header 内 fcmp pred double iv/bound 或 bound/iv
      const std::string condToken = stripAnyType(hParts[0]);
      const Inst* condInst = nullptr;
      for (const auto& inst : fn.blocks[h].insts) {
        if (!inst.removed && inst.result == condToken) condInst = &inst;
      }
      if (condInst == nullptr || condInst->opcode != "fcmp") continue;
      const std::size_t sp = condInst->rest.find(' ');
      if (sp == std::string::npos) continue;
      const std::string pred = condInst->rest.substr(0, sp);
      if (pred != "olt" && pred != "ole" && pred != "ogt" && pred != "oge") {
        continue;
      }
      const auto cparts = splitByComma(condInst->rest.substr(sp + 1));
      if (cparts.size() != 2) continue;
      const std::string ca = stripAnyType(cparts[0]);
      const std::string cb = trim(cparts[1]);
      double bound = 0.0;
      bool lhsIv = false;
      bool boundOk = false;
      if (ca == ivName && parseDoubleLiteral(cb, bound)) {
        lhsIv = true;
        boundOk = true;
      } else if (cb == ivName && parseDoubleLiteral(ca, bound)) {
        lhsIv = false;
        boundOk = true;
      }
      if (!boundOk) continue;

      // 归纳变量初始值必须是常量
      double init = 0.0;
      bool initOk = false;
      for (const auto& pe : phiEntries) {
        if (pe.result == ivName && parseDoubleLiteral(pe.initVal, init)) {
          initOk = true;
        }
      }
      if (!initOk) continue;

      // 模拟归纳变量求 trip count（受最大展开阈值约束）
      const int kMaxUnroll = 32;
      int trip = 0;
      double cur = init;
      bool simOk = true;
      while (true) {
        const bool cond = lhsIv ? evalDoubleCmp(pred, cur, bound)
                                : evalDoubleCmp(pred, bound, cur);
        if (!cond) break;
        ++trip;
        if (trip > kMaxUnroll) {
          simOk = false;
          break;
        }
        cur = cur + step;
        if (!std::isfinite(cur)) {
          simOk = false;
          break;
        }
      }
      if (!simOk || trip <= 0) continue;

      plan.header = hi;
      plan.latch = static_cast<int>(li);
      plan.body = bodyIdx;
      plan.exitBlock = exitIdx;
      plan.preheaderBlock = pre;
      plan.blocks = loopSet;
      plan.preheaderLabel = fn.blocks[static_cast<std::size_t>(pre)].label;
      plan.latchLabel = fn.blocks[static_cast<std::size_t>(li)].label;
      plan.exitLabel = fn.blocks[static_cast<std::size_t>(exitIdx)].label;
      plan.bodyLabel = fn.blocks[static_cast<std::size_t>(bodyIdx)].label;
      plan.phis = std::move(phiEntries);
      plan.tripCount = trip;
      return true;
    }
  }
  return false;
}

std::string substituteByMaps(
    const std::string& text,
    const std::unordered_map<std::string, std::string>& values,
    const std::unordered_map<std::string, std::string>& labels) {
  std::string out = text;
  for (const auto& kv : values) out = replaceToken(out, kv.first, kv.second);
  for (const auto& kv : labels) out = replaceToken(out, kv.first, kv.second);
  return out;
}

// 把一个可数循环完全展开 N 份；返回展开的迭代数
int unrollLoop(Func& fn, const LoopPlan& plan, int serial) {
  const int N = plan.tripCount;
  const std::size_t ob = fn.blocks.size();

  int maxTemp = -1;
  for (const auto& block : fn.blocks) {
    for (const auto& inst : block.insts) {
      if (inst.result.size() > 2 && inst.result[0] == '%' &&
          inst.result[1] == 't') {
        const std::string digits = inst.result.substr(2);
        bool allDigits = !digits.empty();
        for (const char c : digits) {
          if (std::isdigit(static_cast<unsigned char>(c)) == 0) allDigits = false;
        }
        if (allDigits) maxTemp = std::max(maxTemp, std::stoi(digits));
      }
    }
  }
  int nextTemp = maxTemp + 1;
  const auto newTemp = [&]() { return "%t" + std::to_string(nextTemp++); };

  std::set<std::string> usedLabels;
  for (const auto& block : fn.blocks) usedLabels.insert(block.label);
  const auto cloneLabel = [&](const std::string& orig, int iter) {
    std::string cand = orig + ".u" + std::to_string(serial) + "_" +
                       std::to_string(iter);
    while (usedLabels.count(cand) != 0) cand += "x";
    usedLabels.insert(cand);
    return cand;
  };

  // 每轮迭代的每个循环块标签
  std::vector<std::unordered_map<int, std::string>> iterLabels(N);
  for (int k = 0; k < N; ++k) {
    for (const int b : plan.blocks) {
      iterLabels[static_cast<std::size_t>(k)][b] =
          cloneLabel(fn.blocks[static_cast<std::size_t>(b)].label, k);
    }
  }
  const std::string headerLabel0 =
      iterLabels[0][plan.header];

  // 循环块按原顺序（header 应最先）克隆
  std::vector<int> loopOrder;
  for (std::size_t i = 0; i < ob; ++i) {
    if (plan.blocks.count(static_cast<int>(i)) != 0) {
      loopOrder.push_back(static_cast<int>(i));
    }
  }
  // 把 header 移到最前
  for (std::size_t i = 0; i < loopOrder.size(); ++i) {
    if (loopOrder[i] == plan.header) {
      std::rotate(loopOrder.begin(), loopOrder.begin() + static_cast<std::ptrdiff_t>(i),
                  loopOrder.begin() + static_cast<std::ptrdiff_t>(i + 1));
      break;
    }
  }

  std::vector<Block> clones;
  std::unordered_map<std::string, std::string> prevMap;
  for (int k = 0; k < N; ++k) {
    std::unordered_map<std::string, std::string> renameMap;
    std::unordered_map<std::string, std::string> labelMap;
    for (const auto& kv : iterLabels[static_cast<std::size_t>(k)]) {
      const std::string& origLabel = fn.blocks[static_cast<std::size_t>(kv.first)].label;
      if (kv.first == plan.header) {
        // 指向 header 的边：非末轮去下一轮 header，末轮去 exit
        const std::string target =
            (k + 1 < N)
                ? iterLabels[static_cast<std::size_t>(k + 1)][plan.header]
                : plan.exitLabel;
        labelMap["%" + origLabel] = "%" + target;
      } else {
        labelMap["%" + origLabel] = "%" + kv.second;
      }
    }
    // header phi 入边值
    for (const auto& pe : plan.phis) {
      std::string val = pe.initVal;
      if (k > 0) val = substituteByMaps(pe.backVal, prevMap, {});
      renameMap[pe.result] = val;
    }

    for (const int bi : loopOrder) {
      const Block& src = fn.blocks[static_cast<std::size_t>(bi)];
      Block dst;
      dst.label = iterLabels[static_cast<std::size_t>(k)][bi];
      for (const auto& inst : src.insts) {
        if (inst.removed) continue;
        if (bi == plan.header && inst.opcode == "phi") continue;
        Inst c;
        if (!inst.result.empty()) c.result = newTemp();
        c.opcode = inst.opcode;
        c.rest = substituteByMaps(inst.rest, renameMap, labelMap);
        if (!inst.result.empty()) renameMap[inst.result] = c.result;
        dst.insts.push_back(std::move(c));
      }
      clones.push_back(std::move(dst));
    }
    prevMap = std::move(renameMap);
  }

  // 计算跳出循环后各 header phi 的最终值（最后一轮 backVal 的克隆）
  std::unordered_map<std::string, std::string> finalPhiValues;
  for (const auto& pe : plan.phis) {
    finalPhiValues[pe.result] = substituteByMaps(pe.backVal, prevMap, {});
  }
  const std::string headerOrigToken = "%" + fn.blocks[static_cast<std::size_t>(plan.header)].label;
  const std::string headerNewToken = "%" + headerLabel0;

  std::vector<Block> newBlocks;
  for (std::size_t i = 0; i < ob; ++i) {
    if (static_cast<int>(i) == plan.header) {
      for (auto& c : clones) newBlocks.push_back(std::move(c));
    }
    if (plan.blocks.count(static_cast<int>(i)) != 0) continue;
    Block block = std::move(fn.blocks[i]);
    for (auto& inst : block.insts) {
      if (inst.removed) continue;
      // 外部到 header 的边改指向第 0 轮 header 克隆
      inst.rest = replaceToken(inst.rest, headerOrigToken, headerNewToken);
      for (const auto& kv : finalPhiValues) {
        inst.rest = replaceToken(inst.rest, kv.first, kv.second);
      }
    }
    newBlocks.push_back(std::move(block));
  }
  fn.blocks = std::move(newBlocks);
  return N;
}

// ---------- 函数内联 ----------

struct CallInfo {
  std::string symbol;
  std::vector<std::string> args;
};

std::string functionSymbol(const std::string& header) {
  const std::size_t at = header.find('@');
  if (at == std::string::npos) return "";
  std::size_t end = at + 1;
  while (end < header.size() && isTokenChar(header[end])) ++end;
  return header.substr(at, end - at);
}

bool parseCallRest(const std::string& rest, CallInfo& out) {
  const std::string t = trim(rest);
  if (!startsWith(t, "double ")) return false;
  const std::size_t at = t.find('@', 7);
  if (at == std::string::npos) return false;
  std::size_t symEnd = at + 1;
  while (symEnd < t.size() && isTokenChar(t[symEnd])) ++symEnd;
  out.symbol = t.substr(at, symEnd - at);
  const std::size_t lp = t.find('(', symEnd);
  const std::size_t rp = t.rfind(')');
  if (lp == std::string::npos || rp == std::string::npos || rp < lp) return false;
  const std::string inside = trim(t.substr(lp + 1, rp - lp - 1));
  out.args.clear();
  if (!inside.empty()) {
    for (const auto& part : splitByComma(inside)) {
      out.args.push_back(stripAnyType(part));
    }
  }
  return true;
}

std::vector<std::string> functionParams(const std::string& header) {
  std::vector<std::string> out;
  const std::size_t lp = header.find('(');
  const std::size_t rp = header.rfind(')');
  if (lp == std::string::npos || rp == std::string::npos || rp <= lp) return out;
  for (const auto& tok : collectTokens(header.substr(lp + 1, rp - lp - 1))) {
    if (!tok.empty() && tok[0] == '%') out.push_back(tok);
  }
  return out;
}

void removeUnusedFunctions(Module& module) {
  std::set<std::string> referenced;
  for (const auto& fn : module.funcs) {
    for (const auto& b : fn.blocks) {
      for (const auto& inst : b.insts) {
        if (inst.removed || inst.opcode != "call") continue;
        CallInfo info;
        if (parseCallRest(inst.rest, info)) referenced.insert(info.symbol);
      }
    }
  }
  std::vector<Func> kept;
  for (auto& fn : module.funcs) {
    const std::string sym = functionSymbol(fn.header);
    if (startsWith(sym, "@fn.") && referenced.count(sym) == 0) continue;
    kept.push_back(std::move(fn));
  }
  module.funcs = std::move(kept);
}

void inlineFunctions(Module& module, int& inlinedCount) {
  if (module.funcs.size() < 2) return;

  std::unordered_map<std::string, const Func*> funcsBySym;
  for (const auto& fn : module.funcs) {
    const std::string sym = functionSymbol(fn.header);
    if (!sym.empty()) funcsBySym[sym] = &fn;
  }

  std::unordered_map<std::string, std::set<std::string>> callGraph;
  for (const auto& fn : module.funcs) {
    const std::string sym = functionSymbol(fn.header);
    for (const auto& block : fn.blocks) {
      for (const auto& inst : block.insts) {
        if (inst.removed || inst.opcode != "call") continue;
        CallInfo info;
        if (parseCallRest(inst.rest, info)) callGraph[sym].insert(info.symbol);
      }
    }
  }

  // 递归 / 相互递归函数不内联
  std::set<std::string> recursive;
  for (const auto& kv : callGraph) {
    const std::string& start = kv.first;
    std::set<std::string> visited;
    std::vector<std::string> stack = {start};
    bool isRec = false;
    while (!stack.empty()) {
      const std::string cur = stack.back();
      stack.pop_back();
      const auto it = callGraph.find(cur);
      if (it == callGraph.end()) continue;
      for (const auto& nxt : it->second) {
        if (nxt == start) {
          isRec = true;
          break;
        }
        if (visited.insert(nxt).second) stack.push_back(nxt);
      }
      if (isRec) break;
    }
    if (isRec) recursive.insert(start);
  }

  int serial = 0;
  for (std::size_t ci = 0; ci < module.funcs.size(); ++ci) {
    Func& caller = module.funcs[ci];
    const std::string callerSym = functionSymbol(caller.header);
    for (int guard = 0; guard < 64; ++guard) {
      bool didInline = false;
      for (std::size_t bi = 0; bi < caller.blocks.size() && !didInline; ++bi) {
        for (std::size_t ii = 0; ii < caller.blocks[bi].insts.size(); ++ii) {
          const Inst& probe = caller.blocks[bi].insts[ii];
          if (probe.removed || probe.opcode != "call" ||
              probe.result.empty()) {
            continue;
          }
          CallInfo info;
          if (!parseCallRest(probe.rest, info)) continue;
          if (info.symbol == callerSym || recursive.count(info.symbol)) continue;
          const auto fit = funcsBySym.find(info.symbol);
          if (fit == funcsBySym.end()) continue;
          const Func& callee = *fit->second;
          if (!startsWith(callee.header, "define double ")) continue;
          const auto params = functionParams(callee.header);
          if (params.size() != info.args.size() || params.empty()) continue;
          if (callee.blocks.empty() || callee.blocks.size() > 32) continue;
          std::size_t calleeInsts = 0;
          for (const auto& b : callee.blocks) calleeInsts += b.insts.size();
          if (calleeInsts > 200) continue;

          const std::string oldResult = probe.result;
          const std::string calleeEntryLabel = callee.blocks[0].label;

          std::set<std::string> usedLabels;
          for (const auto& b : caller.blocks) usedLabels.insert(b.label);
          const auto newLabel = [&](const std::string& base) {
            std::string cand = base;
            while (usedLabels.count(cand) != 0) cand += "x";
            usedLabels.insert(cand);
            return cand;
          };
          int inlineTemp = 0;
          const std::string serialStr = std::to_string(serial);
          const auto newTemp = [&]() {
            return "%inl" + serialStr + "_" + std::to_string(inlineTemp++);
          };
          const std::string contLabel = newLabel("cont." + serialStr);

          std::unordered_map<std::string, std::string> labelMap;
          for (const auto& b : callee.blocks) {
            const std::string newLbl =
                newLabel("inl." + serialStr + "." + b.label);
            labelMap["%" + b.label] = "%" + newLbl;
          }
          const std::string entryCloneLabel =
              labelMap["%" + calleeEntryLabel].substr(1);

          std::unordered_map<std::string, std::string> renameMap;
          for (std::size_t pi = 0; pi < params.size(); ++pi) {
            renameMap[params[pi]] = info.args[pi];
          }
          // 先为被调函数所有 SSA 结果预分配新名字（phi 的回边值可能来自后续块）
          for (const auto& cb : callee.blocks) {
            for (const auto& cins : cb.insts) {
              if (cins.removed || cins.result.empty()) continue;
              renameMap[cins.result] = newTemp();
            }
          }

          std::vector<Block> cloned;
          std::vector<std::pair<std::string, std::string>> returns;
          for (const auto& cb : callee.blocks) {
            Block nb;
            nb.label = labelMap["%" + cb.label].substr(1);
            for (const auto& cins : cb.insts) {
              if (cins.removed) continue;
              if (cins.opcode == "ret") {
                const std::string retVal = substituteByMaps(
                    stripAnyType(cins.rest), renameMap, labelMap);
                returns.emplace_back(retVal, nb.label);
                Inst br;
                br.opcode = "br";
                br.rest = "label %" + contLabel;
                nb.insts.push_back(br);
                continue;
              }
              Inst ni;
              if (!cins.result.empty()) {
                const auto itName = renameMap.find(cins.result);
                ni.result = itName == renameMap.end() ? cins.result : itName->second;
              }
              ni.opcode = cins.opcode;
              ni.rest = substituteByMaps(cins.rest, renameMap, labelMap);
              nb.insts.push_back(std::move(ni));
            }
            cloned.push_back(std::move(nb));
          }
          if (returns.empty()) continue;

          std::string resultReplacement;
          Block cont;
          cont.label = contLabel;
          if (returns.size() == 1) {
            resultReplacement = returns[0].first;
          } else {
            const std::string phiRes = newTemp();
            std::ostringstream pr;
            pr << "double ";
            for (std::size_t k = 0; k < returns.size(); ++k) {
              if (k > 0) pr << ", ";
              pr << "[ " << returns[k].first << ", %" << returns[k].second
                 << " ]";
            }
            Inst phi;
            phi.result = phiRes;
            phi.opcode = "phi";
            phi.rest = pr.str();
            cont.insts.push_back(std::move(phi));
            resultReplacement = phiRes;
          }

          Block original = std::move(caller.blocks[bi]);
          Block prefix;
          prefix.label = original.label;
          for (std::size_t k = 0; k < ii; ++k) {
            if (!original.insts[k].removed) {
              prefix.insts.push_back(std::move(original.insts[k]));
            }
          }
          Inst jmp;
          jmp.opcode = "br";
          jmp.rest = "label %" + entryCloneLabel;
          prefix.insts.push_back(jmp);
          for (std::size_t k = ii + 1; k < original.insts.size(); ++k) {
            if (!original.insts[k].removed) {
              cont.insts.push_back(std::move(original.insts[k]));
            }
          }

          caller.blocks[bi] = std::move(prefix);
          for (auto& cb : cloned) caller.blocks.push_back(std::move(cb));
          caller.blocks.push_back(std::move(cont));

          for (auto& block : caller.blocks) {
            for (auto& ins : block.insts) {
              if (ins.removed) continue;
              ins.rest = replaceToken(ins.rest, oldResult, resultReplacement);
            }
          }

          ++inlinedCount;
          ++serial;
          didInline = true;
          break;
        }
      }
      if (!didInline) break;
    }
  }

  removeUnusedFunctions(module);
}

// ---------- 全局值编号（GVN）/ 公共子表达式消除（CSE） ----------

int gvnFunction(Func& fn) {
  const std::size_t nb = fn.blocks.size();
  if (nb == 0) return 0;
  const Cfg cfg = buildCfg(fn);
  const DomInfo dom = computeDom(cfg, nb);

  std::vector<int> idom(nb, -1);
  for (std::size_t i = 1; i < nb; ++i) {
    if (!cfg.reachable[i]) continue;
    int best = -1;
    std::size_t bestSize = 0;
    for (const int d : dom.dom[i]) {
      if (d == static_cast<int>(i)) continue;
      const std::size_t sz = dom.dom[static_cast<std::size_t>(d)].size();
      if (best == -1 || sz > bestSize) {
        best = d;
        bestSize = sz;
      }
    }
    idom[i] = best;
  }
  std::vector<std::vector<int>> children(nb);
  for (std::size_t i = 1; i < nb; ++i) {
    if (cfg.reachable[i] && idom[i] >= 0) {
      children[static_cast<std::size_t>(idom[i])].push_back(static_cast<int>(i));
    }
  }

  std::unordered_map<std::string, int> valueNumber;
  std::unordered_map<std::string, std::string> replacements;
  std::unordered_map<std::string, int> constVn;
  int nextVn = 0;
  const auto freshVn = [&]() { return nextVn++; };

  for (const auto& tok : collectTokens(fn.header)) {
    if (tok.size() > 1 && tok[0] == '%' && valueNumber.count(tok) == 0) {
      valueNumber[tok] = freshVn();
    }
  }

  const auto resolveReplace = [&](std::string v) {
    for (int step = 0; step < 8; ++step) {
      const auto it = replacements.find(v);
      if (it == replacements.end()) break;
      v = it->second;
    }
    return v;
  };

  const auto vnOfOperand = [&](const std::string& raw) -> int {
    const std::string tok = resolveReplace(trim(stripAnyType(raw)));
    if (tok.empty()) return freshVn();
    const Constant c = parseValueConstant(tok);
    if (c.kind != Constant::Kind::None) {
      const std::string key = std::string("c:") + llvmTypeName(c.kind) + ":" +
                              constantText(c);
      const auto it = constVn.find(key);
      if (it != constVn.end()) return it->second;
      const int vn = freshVn();
      constVn[key] = vn;
      return vn;
    }
    const auto it = valueNumber.find(tok);
    if (it != valueNumber.end()) return it->second;
    const int vn = freshVn();
    valueNumber[tok] = vn;
    return vn;
  };

  const auto buildKey = [&](const Inst& inst, std::string& key) -> bool {
    const std::string& op = inst.opcode;
    const auto pairKey = [&](const std::string& name, const std::string& aRaw,
                             const std::string& bRaw, bool commutative) {
      std::string a = std::to_string(vnOfOperand(aRaw));
      std::string b = std::to_string(vnOfOperand(bRaw));
      if (commutative && a > b) std::swap(a, b);
      return name + ":" + a + ":" + b;
    };
    if (op == "fadd" || op == "fsub" || op == "fmul" || op == "fdiv" ||
        op == "frem" || op == "xor") {
      const auto parts = splitByComma(inst.rest);
      if (parts.size() != 2) return false;
      const bool comm = (op == "fadd" || op == "fmul" || op == "xor");
      key = pairKey(op, parts[0], parts[1], comm);
      return true;
    }
    if (op == "fneg") {
      const int a = vnOfOperand(inst.rest);
      key = "fneg:" + std::to_string(a);
      return true;
    }
    if (op == "fcmp" || op == "icmp") {
      const std::size_t sp = inst.rest.find(' ');
      if (sp == std::string::npos) return false;
      std::string pred = inst.rest.substr(0, sp);
      const auto parts = splitByComma(inst.rest.substr(sp + 1));
      if (parts.size() != 2) return false;
      std::string aRaw = parts[0];
      std::string bRaw = parts[1];
      if (pred == "ogt") {
        pred = "olt";
        std::swap(aRaw, bRaw);
      } else if (pred == "oge") {
        pred = "ole";
        std::swap(aRaw, bRaw);
      }
      const bool comm =
          (pred == "oeq" || pred == "one" || pred == "eq" || pred == "ne");
      key = pairKey(op + ":" + pred, aRaw, bRaw, comm);
      return true;
    }
    if (op == "select") {
      const auto parts = splitByComma(inst.rest);
      if (parts.size() != 3) return false;
      key = "select:" + std::to_string(vnOfOperand(parts[0])) + ":" +
            std::to_string(vnOfOperand(parts[1])) + ":" +
            std::to_string(vnOfOperand(parts[2]));
      return true;
    }
    return false;
  };

  std::unordered_map<std::string, std::pair<std::string, int>> table;
  int redundant = 0;

  std::function<void(int)> dfs;
  dfs = [&](int b) {
    std::vector<std::string> addedKeys;
    Block& block = fn.blocks[static_cast<std::size_t>(b)];
    for (auto& inst : block.insts) {
      if (inst.removed || inst.result.empty()) continue;
      if (inst.opcode == "phi") {
        if (valueNumber.count(inst.result) == 0) {
          valueNumber[inst.result] = freshVn();
        }
        continue;
      }
      std::string key;
      if (!buildKey(inst, key)) {
        if (valueNumber.count(inst.result) == 0) {
          valueNumber[inst.result] = freshVn();
        }
        continue;
      }
      const auto found = table.find(key);
      if (found != table.end()) {
        replacements[inst.result] = found->second.first;
        valueNumber[inst.result] = found->second.second;
        inst.removed = true;
        ++redundant;
      } else {
        const int vn = freshVn();
        valueNumber[inst.result] = vn;
        table[key] = {inst.result, vn};
        addedKeys.push_back(key);
      }
    }
    for (const int child : children[static_cast<std::size_t>(b)]) dfs(child);
    for (const auto& key : addedKeys) table.erase(key);
  };
  if (cfg.reachable[0]) dfs(0);

  if (!replacements.empty()) {
    for (auto& block : fn.blocks) {
      for (auto& inst : block.insts) {
        if (inst.removed) continue;
        for (const auto& kv : replacements) {
          inst.rest = replaceToken(inst.rest, kv.first, kv.second);
        }
      }
    }
  }
  return redundant;
}

// ---------- 循环不变量外提（LICM）与循环内存访问分析（LAA） ----------

// 保守别名判断：相同指针必别名；不同全局 / 不同 alloca / 全局与栈槽位不可别名
bool mayAliasPointers(const std::string& a, const std::string& b) {
  if (a.empty() || b.empty()) return true;
  if (a == b) return true;
  const bool ag = startsWith(a, "@g.");
  const bool bg = startsWith(b, "@g.");
  const bool al = startsWith(a, "%v.");
  const bool bl = startsWith(b, "%v.");
  if (ag && bg) return false;
  if (al && bl) return false;
  if ((ag && bl) || (al && bg)) return false;
  return true;
}

// 当循环 header 有多个循环外前驱时，创建一个合并 preheader：
// 把循环外前驱的边重定向到新块，新块用 phi 合并各 header phi 的循环外入边
bool createLicmPreheader(Func& fn, const Cfg& cfg, int h,
                         const std::set<int>& loopBlocks,
                         const std::vector<int>& outsidePreds) {
  if (outsidePreds.size() < 2) return false;
  for (const int b : loopBlocks) {
    if (b == h) continue;
    for (const int p : cfg.pred[static_cast<std::size_t>(b)]) {
      if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
      if (loopBlocks.count(p) == 0) return false;
    }
  }
  const std::set<int> uniquePreds(outsidePreds.begin(), outsidePreds.end());
  if (uniquePreds.size() != outsidePreds.size()) return false;

  std::set<std::string> usedLabels;
  std::set<std::string> usedNames;
  for (const auto& block : fn.blocks) {
    usedLabels.insert(block.label);
    for (const auto& inst : block.insts) {
      if (!inst.result.empty()) usedNames.insert(inst.result);
    }
  }
  std::string preLabel = "preheader.licm";
  int sfx = 0;
  while (usedLabels.count(preLabel) != 0) {
    preLabel = "preheader.licm." + std::to_string(sfx++);
  }
  int tempSerial = 0;
  const auto freshTemp = [&]() {
    std::string n;
    do {
      n = "%licmp" + std::to_string(tempSerial++);
    } while (usedNames.count(n) != 0);
    usedNames.insert(n);
    return n;
  };

  std::set<std::string> outsideLabels;
  for (const int p : outsidePreds) {
    outsideLabels.insert(fn.blocks[static_cast<std::size_t>(p)].label);
  }

  struct Rewrite {
    std::size_t instIndex = 0;
    std::string type;
    std::vector<std::pair<std::string, std::string>> outsideIn;
    std::vector<std::pair<std::string, std::string>> keepIn;
  };
  std::vector<Rewrite> rewrites;
  for (std::size_t k = 0; k < fn.blocks[static_cast<std::size_t>(h)].insts.size();
       ++k) {
    const Inst& inst = fn.blocks[static_cast<std::size_t>(h)].insts[k];
    if (inst.removed || inst.opcode != "phi") continue;
    const auto pairs = parsePhiOperands(inst.rest);
    if (pairs.empty()) continue;
    const std::size_t sp = inst.rest.find(' ');
    const std::string type =
        sp == std::string::npos ? "" : inst.rest.substr(0, sp);
    Rewrite rw;
    rw.instIndex = k;
    rw.type = type;
    for (const auto& pr : pairs) {
      const std::string predRaw = trim(pr.second);
      const std::string pred = (!predRaw.empty() && predRaw[0] == '%')
                                   ? predRaw.substr(1)
                                   : predRaw;
      if (outsideLabels.count(pred) != 0) {
        rw.outsideIn.emplace_back(trim(pr.first), "%" + pred);
      } else {
        rw.keepIn.push_back(pr);
      }
    }
    if (rw.outsideIn.empty()) return false;
    rewrites.push_back(std::move(rw));
  }

  Block pre;
  pre.label = preLabel;
  for (auto& rw : rewrites) {
    const std::string prePhi = freshTemp();
    Inst p;
    p.result = prePhi;
    p.opcode = "phi";
    std::ostringstream ps;
    ps << rw.type << " ";
    for (std::size_t i = 0; i < rw.outsideIn.size(); ++i) {
      if (i > 0) ps << ", ";
      ps << "[ " << rw.outsideIn[i].first << ", " << rw.outsideIn[i].second
         << " ]";
    }
    p.rest = ps.str();
    pre.insts.push_back(std::move(p));

    std::ostringstream hs;
    hs << rw.type << " ";
    bool first = true;
    for (const auto& pr : rw.keepIn) {
      if (!first) hs << ", ";
      hs << "[ " << pr.first << ", " << pr.second << " ]";
      first = false;
    }
    if (!first) hs << ", ";
    hs << "[ " << prePhi << ", %" << preLabel << " ]";
    fn.blocks[static_cast<std::size_t>(h)].insts[rw.instIndex].rest = hs.str();
  }
  Inst br;
  br.opcode = "br";
  br.rest = "label %" + fn.blocks[static_cast<std::size_t>(h)].label;
  pre.insts.push_back(std::move(br));

  const std::string headerLabel =
      fn.blocks[static_cast<std::size_t>(h)].label;
  for (const int p : outsidePreds) {
    for (auto& inst : fn.blocks[static_cast<std::size_t>(p)].insts) {
      if (!inst.removed && inst.opcode == "br") {
        inst.rest = replaceToken(inst.rest, "%" + headerLabel, "%" + preLabel);
      }
    }
  }
  fn.blocks.push_back(std::move(pre));
  return true;
}

// 当循环 header 的唯一循环外前驱是条件分支（或指向别处）时，在 pre→header 边上切出专用 preheader
bool splitPreheaderEdge(Func& fn, const Cfg& cfg, int h, int pre) {
  const std::string headerLabel = fn.blocks[static_cast<std::size_t>(h)].label;
  const std::string preBlockLabel =
      fn.blocks[static_cast<std::size_t>(pre)].label;

  bool hasEdge = false;
  for (const auto& inst : fn.blocks[static_cast<std::size_t>(pre)].insts) {
    if (!inst.removed && inst.opcode == "br" &&
        replaceToken(inst.rest, "%" + headerLabel, "%" + headerLabel).find(
            "%" + headerLabel) != std::string::npos) {
      // replaceToken 不改变相同字符串，这里直接做独立 token 探测
      const auto tokens = collectTokens(inst.rest);
      for (const auto& tok : tokens) {
        if (tok == "%" + headerLabel) hasEdge = true;
      }
    }
  }
  if (!hasEdge) return false;

  std::set<std::string> usedLabels;
  for (const auto& block : fn.blocks) usedLabels.insert(block.label);
  std::string newLabel = "preheader.licm";
  int sfx = 0;
  while (usedLabels.count(newLabel) != 0) {
    newLabel = "preheader.licm." + std::to_string(sfx++);
  }

  // 先把 header phis 中来自 pre 的入边改成来自新 preheader
  bool changedPhi = false;
  for (auto& inst : fn.blocks[static_cast<std::size_t>(h)].insts) {
    if (inst.removed || inst.opcode != "phi") continue;
    const auto pairs = parsePhiOperands(inst.rest);
    if (pairs.empty()) continue;
    const std::size_t sp = inst.rest.find(' ');
    const std::string type =
        sp == std::string::npos ? "" : inst.rest.substr(0, sp);
    std::ostringstream rest;
    rest << type << " ";
    for (std::size_t i = 0; i < pairs.size(); ++i) {
      if (i > 0) rest << ", ";
      const std::string predRaw = trim(pairs[i].second);
      const std::string pred = (!predRaw.empty() && predRaw[0] == '%')
                                   ? predRaw.substr(1)
                                   : predRaw;
      const std::string outPred =
          (pred == preBlockLabel) ? ("%" + newLabel) : pairs[i].second;
      if (pred == preBlockLabel) changedPhi = true;
      rest << "[ " << pairs[i].first << ", " << outPred << " ]";
    }
    inst.rest = rest.str();
  }
  (void)changedPhi;

  // 把 pre 块中指向 header 的边重定向到新 preheader
  bool redirected = false;
  for (auto& inst : fn.blocks[static_cast<std::size_t>(pre)].insts) {
    if (!inst.removed && inst.opcode == "br") {
      const std::string newRest =
          replaceToken(inst.rest, "%" + headerLabel, "%" + newLabel);
      if (newRest != inst.rest) {
        inst.rest = newRest;
        redirected = true;
      }
    }
  }
  if (!redirected) return false;

  Block nb;
  nb.label = newLabel;
  Inst br;
  br.opcode = "br";
  br.rest = "label %" + headerLabel;
  nb.insts.push_back(std::move(br));
  fn.blocks.push_back(std::move(nb));
  (void)cfg;
  return true;
}

int licmFunction(Func& fn) {
  if (fn.blocks.empty()) return 0;
  int totalHoisted = 0;

  for (int round = 0; round < 12; ++round) {
    const std::size_t nb = fn.blocks.size();
    const Cfg cfg = buildCfg(fn);
    const DomInfo dom = computeDom(cfg, nb);
    bool changed = false;
    bool cfgChanged = false;
    bool restart = false;

    for (std::size_t li = 1; li < nb && !restart; ++li) {
      if (!cfg.reachable[li]) continue;
      for (const int hi : cfg.succ[li]) {
        const std::size_t h = static_cast<std::size_t>(hi);
        if (hi == static_cast<int>(li) || !cfg.reachable[h]) continue;
        if (dom.dom[li].count(hi) == 0) continue;  // 回边 L -> H

        std::set<int> loopBlocks;
        loopBlocks.insert(hi);
        std::vector<int> stack = {static_cast<int>(li)};
        while (!stack.empty()) {
          const int b = stack.back();
          stack.pop_back();
          if (b != hi) loopBlocks.insert(b);
          for (const int p : cfg.pred[static_cast<std::size_t>(b)]) {
            if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
            if (p != hi && loopBlocks.count(p) == 0) stack.push_back(p);
          }
        }

        // 唯一 preheader：header 在循环外的前驱；多个外前驱时自动创建合并 preheader
        int pre = -1;
        int outside = 0;
        std::vector<int> outsidePreds;
        for (const int p : cfg.pred[h]) {
          if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
          if (loopBlocks.count(p) == 0) {
            ++outside;
            pre = p;
            outsidePreds.push_back(p);
          }
        }
        if (outside != 1) {
          if (outside >= 2 &&
              createLicmPreheader(fn, cfg, hi, loopBlocks, outsidePreds)) {
            changed = true;
            cfgChanged = true;
            restart = true;
            break;
          }
          continue;
        }
        if (pre < 0) continue;

        // preheader 必须是“无条件只跳到 header”的专用块；条件分支边先切出新的 preheader
        bool dedicatedPreheader = false;
        {
          const Inst* pbr = nullptr;
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(pre)].insts) {
            if (!inst.removed && inst.opcode == "br") pbr = &inst;
          }
          if (pbr != nullptr) {
            std::string targetLabel;
            if (labelOfBranchTarget(pbr->rest, targetLabel) &&
                targetLabel == fn.blocks[h].label &&
                trim(pbr->rest).find(',') == std::string::npos) {
              dedicatedPreheader = true;
            }
          }
        }
        if (!dedicatedPreheader) {
          if (splitPreheaderEdge(fn, cfg, hi, pre)) {
            changed = true;
            cfgChanged = true;
            restart = true;
            break;
          }
          continue;
        }

        std::set<std::string> loopDefs;
        for (const int b : loopBlocks) {
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (!inst.removed && !inst.result.empty()) {
              loopDefs.insert(inst.result);
            }
          }
        }
        bool loopHasCall = false;
        std::vector<std::string> storePtrs;
        for (const int b : loopBlocks) {
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (inst.removed) continue;
            if (inst.opcode == "call") loopHasCall = true;
            if (inst.opcode == "store") {
              storePtrs.push_back(ptrOfLoadStore(inst));
            }
          }
        }

        std::set<std::string> hoistedNames;
        bool loopChanged = true;
        while (loopChanged) {
          loopChanged = false;
          for (const int b : loopBlocks) {
            Block& block = fn.blocks[static_cast<std::size_t>(b)];
            for (std::size_t ii = 0; ii < block.insts.size(); ++ii) {
              Inst& inst = block.insts[ii];
              if (inst.removed || inst.result.empty()) continue;
              const std::string& op = inst.opcode;
              const bool isPure =
                  (op == "fadd" || op == "fsub" || op == "fmul" ||
                   op == "fdiv" || op == "frem" || op == "fneg" ||
                   op == "fcmp" || op == "icmp" || op == "xor" ||
                   op == "select");
              bool isSafeLoad = false;
              if (op == "load" && !loopHasCall) {
                // 循环访问分析：load 的指针与循环内所有 store 均不可别名才可外提
                const std::string loadPtr = ptrOfLoadStore(inst);
                isSafeLoad = true;
                for (const auto& storePtr : storePtrs) {
                  if (mayAliasPointers(loadPtr, storePtr)) {
                    isSafeLoad = false;
                    break;
                  }
                }
              }
              if (!isPure && !isSafeLoad) continue;
              bool invariant = true;
              for (const auto& tok : collectTokens(inst.rest)) {
                if (tok.empty() || tok[0] != '%') continue;  // @ 指针常量视为不变
                if (loopDefs.count(tok) != 0 && hoistedNames.count(tok) == 0) {
                  invariant = false;
                  break;
                }
              }
              if (!invariant) continue;

              // 移动到 preheader 的终止 br 之前
              Block& preBlock = fn.blocks[static_cast<std::size_t>(pre)];
              std::size_t insertAt = preBlock.insts.size();
              for (std::size_t k = preBlock.insts.size(); k-- > 0;) {
                if (!preBlock.insts[k].removed &&
                    preBlock.insts[k].opcode == "br") {
                  insertAt = k;
                  break;
                }
              }
              Inst moved = inst;
              inst.removed = true;
              preBlock.insts.insert(
                  preBlock.insts.begin() + static_cast<std::ptrdiff_t>(insertAt),
                  std::move(moved));
              hoistedNames.insert(inst.result);
              ++totalHoisted;
              changed = true;
              loopChanged = true;
            }
          }
        }
      }
    }
    if (!changed) break;
    if (cfgChanged) continue;
  }
  return totalHoisted;
}

// ---------- 循环强度削减（LSR） ----------

int lsrFunction(Func& fn) {
  const std::size_t nb = fn.blocks.size();
  if (nb == 0) return 0;
  const Cfg cfg = buildCfg(fn);
  const DomInfo dom = computeDom(cfg, nb);
  int reduced = 0;

  std::set<std::string> usedNames;
  for (const auto& b : fn.blocks) {
    for (const auto& inst : b.insts) {
      if (!inst.result.empty()) usedNames.insert(inst.result);
    }
  }
  int freshSerial = 0;
  const auto freshName = [&]() {
    std::string name;
    do {
      name = "%lsr" + std::to_string(freshSerial++);
    } while (usedNames.count(name) != 0);
    usedNames.insert(name);
    return name;
  };

  for (std::size_t li = 1; li < nb; ++li) {
    if (!cfg.reachable[li]) continue;
    for (const int hi : cfg.succ[li]) {
      const std::size_t h = static_cast<std::size_t>(hi);
      if (hi == static_cast<int>(li) || !cfg.reachable[h]) continue;
      if (dom.dom[li].count(hi) == 0) continue;

      std::set<int> loopBlocks;
      loopBlocks.insert(hi);
      std::vector<int> stack = {static_cast<int>(li)};
      while (!stack.empty()) {
        const int b = stack.back();
        stack.pop_back();
        if (b != hi) loopBlocks.insert(b);
        for (const int p : cfg.pred[static_cast<std::size_t>(b)]) {
          if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
          if (p != hi && loopBlocks.count(p) == 0) stack.push_back(p);
        }
      }
      int pre = -1;
      int outside = 0;
      for (const int p : cfg.pred[h]) {
        if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
        if (loopBlocks.count(p) == 0) {
          ++outside;
          pre = p;
        }
      }
      if (outside != 1 || pre < 0) continue;
      const std::string preLabel = fn.blocks[static_cast<std::size_t>(pre)].label;
      const std::string latchLabel = fn.blocks[li].label;

      std::set<std::string> loopDefs;
      for (const int b : loopBlocks) {
        for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
          if (!inst.removed && !inst.result.empty()) loopDefs.insert(inst.result);
        }
      }

      struct Iv {
        std::string name;
        std::string initOperand;
        double step = 0.0;
      };
      std::vector<Iv> ivs;
      for (const auto& inst : fn.blocks[h].insts) {
        if (inst.removed || inst.opcode != "phi") continue;
        const auto pairs = parsePhiOperands(inst.rest);
        std::string initVal;
        std::string backVal;
        bool haveInit = false;
        bool haveBack = false;
        for (const auto& pr : pairs) {
          const std::string predRaw = trim(pr.second);
          const std::string pred = (!predRaw.empty() && predRaw[0] == '%')
                                       ? predRaw.substr(1)
                                       : predRaw;
          if (pred == preLabel) {
            initVal = trim(pr.first);
            haveInit = true;
          } else if (pred == latchLabel) {
            backVal = trim(pr.first);
            haveBack = true;
          }
        }
        if (!haveInit || !haveBack || backVal.empty() || backVal[0] != '%') {
          continue;
        }
        const Inst* defInst = nullptr;
        for (const int b : loopBlocks) {
          for (const auto& di : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (!di.removed && di.result == backVal) defInst = &di;
          }
        }
        if (defInst == nullptr ||
            (defInst->opcode != "fadd" && defInst->opcode != "fsub")) {
          continue;
        }
        const auto parts = splitByComma(defInst->rest);
        if (parts.size() != 2) continue;
        const std::string a = stripAnyType(parts[0]);
        const std::string b = trim(parts[1]);
        double c = 0.0;
        double step = 0.0;
        bool ok = false;
        if (a == inst.result && parseDoubleLiteral(b, c)) {
          step = (defInst->opcode == "fadd") ? c : -c;
          ok = true;
        } else if (defInst->opcode == "fadd" && b == inst.result &&
                   parseDoubleLiteral(a, c)) {
          step = c;
          ok = true;
        }
        if (ok && step != 0.0) ivs.push_back({inst.result, initVal, step});
      }
      if (ivs.empty()) continue;

      struct Cand {
        std::string result;
        std::string iv;
        std::string mult;
        std::string init;
        double step = 0.0;
      };
      std::vector<Cand> cands;
      for (const int b : loopBlocks) {
        for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
          if (inst.removed || inst.result.empty() || inst.opcode != "fmul") {
            continue;
          }
          const auto parts = splitByComma(inst.rest);
          if (parts.size() != 2) continue;
          const std::string a = stripAnyType(parts[0]);
          const std::string rhs = trim(parts[1]);
          for (const auto& iv : ivs) {
            std::string mult;
            if (a == iv.name) mult = rhs;
            else if (rhs == iv.name) mult = a;
            else continue;
            if (!mult.empty() && mult[0] == '%' && loopDefs.count(mult) != 0) {
              continue;  // 乘数在循环内定义且未被提升 → 不满足循环不变
            }
            cands.push_back({inst.result, iv.name, mult, iv.initOperand, iv.step});
            break;
          }
        }
      }
      if (cands.empty()) continue;

      for (const Cand& c : cands) {
        // 目标指令仍存在
        bool stillThere = false;
        for (const int b : loopBlocks) {
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (!inst.removed && inst.result == c.result) stillThere = true;
          }
        }
        if (!stillThere) continue;

        const std::string srPhi = freshName();
        const std::string nextName = freshName();

        double dm = 0.0;
        double di = 0.0;
        const bool multConst = parseDoubleLiteral(c.mult, dm);
        const bool initConst = parseDoubleLiteral(c.init, di);
        std::string initExpr;
        std::string initTemp;
        if (initConst && multConst) {
          initExpr = formatDouble(di * dm);
        } else if (initConst && di == 0.0) {
          initExpr = "0.0";
        } else {
          initTemp = freshName();
        }
        std::string stepExpr;
        std::string stepTemp;
        if (multConst) {
          stepExpr = formatDouble(c.step * dm);
        } else if (c.step == 1.0) {
          stepExpr = c.mult;
        } else {
          stepTemp = freshName();
        }

        Block& preBlock = fn.blocks[static_cast<std::size_t>(pre)];
        const auto insertBeforeTerm = [&](Inst ins) {
          std::size_t at = preBlock.insts.size();
          for (std::size_t k = preBlock.insts.size(); k-- > 0;) {
            if (!preBlock.insts[k].removed &&
                preBlock.insts[k].opcode == "br") {
              at = k;
              break;
            }
          }
          preBlock.insts.insert(
              preBlock.insts.begin() + static_cast<std::ptrdiff_t>(at),
              std::move(ins));
        };
        if (!initTemp.empty()) {
          Inst i1;
          i1.result = initTemp;
          i1.opcode = "fmul";
          i1.rest = "double " + c.init + ", " + c.mult;
          insertBeforeTerm(std::move(i1));
          initExpr = initTemp;
        }
        if (!stepTemp.empty()) {
          Inst i2;
          i2.result = stepTemp;
          i2.opcode = "fmul";
          i2.rest = "double " + formatDouble(c.step) + ", " + c.mult;
          insertBeforeTerm(std::move(i2));
          stepExpr = stepTemp;
        }

        // 插入派生归纳变量 phi（放在 header 现有 phi 之后）
        Block& headerBlock = fn.blocks[h];
        std::size_t phiPos = 0;
        for (std::size_t k = 0; k < headerBlock.insts.size(); ++k) {
          if (!headerBlock.insts[k].removed &&
              headerBlock.insts[k].opcode == "phi") {
            phiPos = k + 1;
          }
        }
        Inst phi;
        phi.result = srPhi;
        phi.opcode = "phi";
        phi.rest = "double [ " + initExpr + ", %" + preLabel + " ], [ " +
                   nextName + ", %" + latchLabel + " ]";
        headerBlock.insts.insert(
            headerBlock.insts.begin() + static_cast<std::ptrdiff_t>(phiPos),
            std::move(phi));

        // latch 块中插入增量 add（br 之前）
        Block& latchBlock = fn.blocks[li];
        std::size_t latchPos = latchBlock.insts.size();
        for (std::size_t k = latchBlock.insts.size(); k-- > 0;) {
          if (!latchBlock.insts[k].removed && latchBlock.insts[k].opcode == "br") {
            latchPos = k;
            break;
          }
        }
        Inst nextIns;
        nextIns.result = nextName;
        nextIns.opcode = "fadd";
        nextIns.rest = "double " + srPhi + ", " + stepExpr;
        latchBlock.insts.insert(
            latchBlock.insts.begin() + static_cast<std::ptrdiff_t>(latchPos),
            std::move(nextIns));

        // 删除原 fmul，并把其使用替换为派生 phi
        for (auto& block : fn.blocks) {
          for (auto& inst : block.insts) {
            if (!inst.removed && inst.result == c.result) inst.removed = true;
          }
        }
        for (auto& block : fn.blocks) {
          for (auto& inst : block.insts) {
            if (!inst.removed) {
              inst.rest = replaceToken(inst.rest, c.result, srPhi);
            }
          }
        }
        ++reduced;
      }
    }
  }
  return reduced;
}

// ---------- 循环内存访问分析报告（Loop Access Analysis） ----------

std::string joinPointerSet(const std::set<std::string>& s) {
  if (s.empty()) return "(none)";
  std::ostringstream out;
  bool first = true;
  for (const auto& v : s) {
    if (!first) out << ", ";
    out << v;
    first = false;
  }
  return out.str();
}

std::string loopAccessReport(const Module& module) {
  std::ostringstream out;
  for (const auto& fn : module.funcs) {
    const std::size_t nb = fn.blocks.size();
    if (nb == 0) continue;
    const Cfg cfg = buildCfg(fn);
    const DomInfo dom = computeDom(cfg, nb);
    out << "function " << functionSymbol(fn.header) << "\n";
    bool anyLoop = false;
    std::set<std::pair<int, int>> seen;
    for (std::size_t li = 1; li < nb; ++li) {
      if (!cfg.reachable[li]) continue;
      for (const int hi : cfg.succ[li]) {
        const std::size_t h = static_cast<std::size_t>(hi);
        if (hi == static_cast<int>(li) || !cfg.reachable[h]) continue;
        if (dom.dom[li].count(hi) == 0) continue;
        if (!seen.insert({hi, static_cast<int>(li)}).second) continue;
        anyLoop = true;

        std::set<int> loopBlocks;
        loopBlocks.insert(hi);
        std::vector<int> stack = {static_cast<int>(li)};
        while (!stack.empty()) {
          const int b = stack.back();
          stack.pop_back();
          if (b != hi) loopBlocks.insert(b);
          for (const int p : cfg.pred[static_cast<std::size_t>(b)]) {
            if (!cfg.reachable[static_cast<std::size_t>(p)]) continue;
            if (p != hi && loopBlocks.count(p) == 0) stack.push_back(p);
          }
        }

        std::set<std::string> loads;
        std::set<std::string> stores;
        int callCount = 0;
        for (const int b : loopBlocks) {
          for (const auto& inst : fn.blocks[static_cast<std::size_t>(b)].insts) {
            if (inst.removed) continue;
            if (inst.opcode == "load") {
              const std::string p = ptrOfLoadStore(inst);
              loads.insert(p.empty() ? "(unknown)" : p);
            } else if (inst.opcode == "store") {
              const std::string p = ptrOfLoadStore(inst);
              stores.insert(p.empty() ? "(unknown)" : p);
            } else if (inst.opcode == "call") {
              ++callCount;
            }
          }
        }

        std::set<std::string> reasons;
        if (callCount > 0) reasons.insert("call may read/write memory");
        for (const auto& sp : stores) {
          bool readSame = false;
          for (const auto& lp : loads) {
            if (lp == sp) {
              readSame = true;
            } else if (mayAliasPointers(lp, sp)) {
              reasons.insert("read " + lp + " may alias store " + sp);
            }
          }
          if (readSame) {
            reasons.insert("read/write alias on " + sp +
                           " (loop-carried RAW/WAR)");
          } else {
            reasons.insert("store update on " + sp +
                           " (loop-carried WAW)");
          }
        }

        std::string dependence;
        if (!reasons.empty()) {
          bool first = true;
          for (const auto& r : reasons) {
            if (!first) dependence += "; ";
            dependence += r;
            first = false;
          }
        } else if (loads.empty() && stores.empty() && callCount == 0) {
          dependence = "none (no memory access)";
        } else {
          dependence = "none (read-only memory)";
        }
        const bool parallelizable = stores.empty() && callCount == 0;

        out << "  loop header=" << fn.blocks[h].label
            << " blocks=" << loopBlocks.size()
            << " latch=" << fn.blocks[li].label << ":\n";
        out << "    loads : " << joinPointerSet(loads) << "\n";
        out << "    stores: " << joinPointerSet(stores) << "\n";
        out << "    calls : "
            << (callCount == 0 ? std::string("(none)")
                               : std::to_string(callCount) + " call(s)")
            << "\n";
        out << "    dependence: " << dependence << "\n";
        out << "    parallelizable: " << (parallelizable ? "yes" : "no")
            << "\n";
      }
    }
    if (!anyLoop) out << "  (no loops)\n";
  }
  return out.str();
}

}  // namespace

OptimizeResult optimizeLlvmIr(const std::string& irText,
                              const OptimizeOptions& options) {
  OptimizeResult result;
  Module module;
  if (!parseModule(irText, module)) return result;

  if (options.mem2reg) {
    const GlobalInfo globals = analyzeGlobals(module);
    for (std::size_t fi = 0; fi < module.funcs.size(); ++fi) {
      const int n = mem2regFunction(module.funcs[fi], static_cast<int>(fi),
                                    globals);
      result.promoted += n;
    }
    // 删除不再被引用的 @g 声明
    std::set<std::string> usedGlobals;
    for (const auto& fn : module.funcs) {
      for (const auto& block : fn.blocks) {
        for (const auto& inst : block.insts) {
          if (inst.removed) continue;
          for (const auto& tok : collectTokens(inst.rest)) {
            if (startsWith(tok, "@g.")) usedGlobals.insert(tok);
          }
        }
      }
    }
    std::vector<std::string> newPrelude;
    for (const auto& line : module.prelude) {
      const std::string t = trim(line);
      if (startsWith(t, "@g.")) {
        const std::size_t eq = t.find(" = ");
        const std::string name =
            eq == std::string::npos ? "" : trim(t.substr(0, eq));
        if (!name.empty() && usedGlobals.count(name) == 0) continue;
      }
      newPrelude.push_back(line);
    }
    module.prelude = std::move(newPrelude);
  }

  if (options.inlineCalls) {
    inlineFunctions(module, result.inlinedCalls);
  }

  if (options.fold && options.unroll) {
    int serial = 0;
    for (auto& fn : module.funcs) {
      for (int pass = 0; pass < 8; ++pass) {
        const Cfg cfg = buildCfg(fn);
        const DomInfo dom = computeDom(cfg, fn.blocks.size());
        LoopPlan plan;
        if (!analyzeLoop(fn, cfg, dom, plan)) break;
        const int n = unrollLoop(fn, plan, serial++);
        result.unrolledLoops += 1;
        result.unrolledIterations += n;
      }
    }
  }

  const int maxOuterIter = (options.fold && options.unroll) ? 24 : 8;
  for (int iter = 0; iter < maxOuterIter; ++iter) {
    int changed = 0;
    if (options.fold) {
      for (auto& fn : module.funcs) {
        const int n = foldFunction(fn) + propagateConstants(fn);
        result.folded += n;
        changed += n;
      }
    }
    if (options.licm) {
      for (auto& fn : module.funcs) {
        const int n = licmFunction(fn);
        result.licmHoisted += n;
        changed += n;
      }
    }
    if (options.gvn) {
      for (auto& fn : module.funcs) {
        const int n = gvnFunction(fn);
        result.gvnRedundant += n;
        changed += n;
      }
    }
    if (options.lsr) {
      for (auto& fn : module.funcs) {
        const int n = lsrFunction(fn);
        result.lsrReduced += n;
        changed += n;
      }
    }
    if (options.dce) {
      for (auto& fn : module.funcs) {
        const int n = dceFunction(fn);
        result.removed += n;
        changed += n;
      }
    }
    if (options.fold) {
      for (auto& fn : module.funcs) {
        const int n = simplifyCfgFunction(fn);
        result.removed += n;
        changed += n;
      }
    }
    if (changed == 0) break;
  }

  result.ir = printModule(module);

  if (options.analyzeLiveness) {
    std::ostringstream report;
    for (const auto& fn : module.funcs) appendLiveness(fn, report);
    result.liveness = report.str();
  }
  if (options.analyzeLoopAccess) {
    result.loopAccess = loopAccessReport(module);
  }
  return result;
}

}  // namespace mini
