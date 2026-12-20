#include "mini/diagnostic.h"

#include <algorithm>
#include <ostream>

namespace mini {

void DiagnosticSink::error(int line, int col, std::string message) {
  items_.push_back({line, col, std::move(message), false});
}

void DiagnosticSink::warning(int line, int col, std::string message) {
  items_.push_back({line, col, std::move(message), true});
}

bool DiagnosticSink::hasErrors() const {
  for (const auto& d : items_) {
    if (!d.isWarning) return true;
  }
  return false;
}

bool DiagnosticSink::hasWarnings() const {
  for (const auto& d : items_) {
    if (d.isWarning) return true;
  }
  return false;
}

const std::vector<Diagnostic>& DiagnosticSink::diagnostics() const {
  return items_;
}

void DiagnosticSink::clearWarnings() {
  items_.erase(std::remove_if(items_.begin(), items_.end(),
                              [](const Diagnostic& d) { return d.isWarning; }),
               items_.end());
}

void DiagnosticSink::printTo(std::ostream& out,
                             const std::string& file) const {
  for (const auto& d : items_) {
    out << file << ":" << d.line << ":" << d.col << ": "
        << (d.isWarning ? "warning: " : "error: ") << d.message << "\n";
  }
}

void DiagnosticSink::printWarningsTo(std::ostream& out,
                                     const std::string& file) const {
  for (const auto& d : items_) {
    if (!d.isWarning) continue;
    out << file << ":" << d.line << ":" << d.col << ": warning: " << d.message
        << "\n";
  }
}

}  // namespace mini
