#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace mini {

struct Diagnostic {
  int line = 0;
  int col = 0;
  std::string message;
  bool isWarning = false;
};

class DiagnosticSink {
 public:
  void error(int line, int col, std::string message);
  void warning(int line, int col, std::string message);
  bool hasErrors() const;
  bool hasWarnings() const;
  const std::vector<Diagnostic>& diagnostics() const;
  void clearWarnings();

  // 输出格式：<file>:<line>:<col>: error|warning: <message>
  void printTo(std::ostream& out, const std::string& file = "<source>") const;
  void printWarningsTo(std::ostream& out,
                       const std::string& file = "<source>") const;

 private:
  std::vector<Diagnostic> items_;
};

}  // namespace mini
