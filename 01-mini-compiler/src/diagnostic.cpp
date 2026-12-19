#include "mini/diagnostic.h"

#include <ostream>

namespace mini {

void DiagnosticSink::error(int line, int col, std::string message) {
  items_.push_back({line, col, std::move(message)});
}

bool DiagnosticSink::hasErrors() const { return !items_.empty(); }

const std::vector<Diagnostic>& DiagnosticSink::diagnostics() const {
  return items_;
}

void DiagnosticSink::printTo(std::ostream& out, const std::string& file) const {
  for (const auto& d : items_) {
    out << file << ":" << d.line << ":" << d.col << ": error: " << d.message
        << "\n";
  }
}

}  // namespace mini
