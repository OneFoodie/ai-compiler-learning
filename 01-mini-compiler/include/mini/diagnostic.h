#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace mini {

struct Diagnostic {
  int line = 0;
  int col = 0;
  std::string message;
};

class DiagnosticSink {
 public:
  void error(int line, int col, std::string message);
  bool hasErrors() const;
  const std::vector<Diagnostic>& diagnostics() const;

  // 输出格式：<file>:<line>:<col>: error: <message>
  void printTo(std::ostream& out, const std::string& file = "<source>") const;

 private:
  std::vector<Diagnostic> items_;
};

}  // namespace mini
