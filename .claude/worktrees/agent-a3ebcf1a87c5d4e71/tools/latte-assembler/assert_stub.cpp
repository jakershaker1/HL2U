// Minimal assertFailed/assertWarnFailed for the standalone latte-assembler.
//
// decaf-emu's own src/common/src/assert.cpp routes assertions through spdlog
// and a platform stack-trace backend, which would drag spdlog plus the whole
// platform_{win,posix}_* layer into what is otherwise a self-contained
// command-line tool. For a tool, printing the failure and aborting is the
// entire useful behaviour.

#include <cstdlib>
#include <iostream>
#include <string>

void
assertFailed(const char *file,
             unsigned line,
             const char *expression,
             const std::string &message)
{
   std::cerr << "Assertion failed: " << expression << "\n"
             << "  at " << file << ":" << line << "\n";
   if (!message.empty()) {
      std::cerr << "  " << message << "\n";
   }
   std::cerr.flush();
   std::abort();
}

void
assertWarnFailed(const char *file,
                 unsigned line,
                 const char *expression,
                 const std::string &message)
{
   std::cerr << "Warning: assertion failed: " << expression << "\n"
             << "  at " << file << ":" << line << "\n";
   if (!message.empty()) {
      std::cerr << "  " << message << "\n";
   }
   std::cerr.flush();
}
