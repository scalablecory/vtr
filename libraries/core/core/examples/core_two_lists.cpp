// A clinic calls its patients in the order they came, but the urgent ones first. A patient
// can be in both lists at once.
#include <cstdio>
#include <vtr/core/intrusive.hpp>

// guide: hooks
struct waiting : vtr::list_hook {};
struct urgent : vtr::list_hook {};

struct patient : waiting, urgent {
  const char* name;
  explicit patient(const char* n) : name(n) {}
};
// guide: end

int main() {
  // guide: use
  patient ada("Ada"), grace("Grace"), linus("Linus");
  vtr::intrusive_list<patient, waiting> everyone;
  vtr::intrusive_list<patient, urgent> first;
  everyone.push_back(ada);
  everyone.push_back(grace);
  everyone.push_back(linus);
  first.push_back(linus);

  while (!everyone.empty()) {
    patient& next = first.empty() ? everyone.front() : first.front();
    std::printf("%s, please%s\n", next.name, next.urgent::linked() ? " (urgent)" : "");
    everyone.erase(next);
    if (next.urgent::linked())
      first.erase(next);
  }
  // guide: end
}
