#pragma once
// As much JSON as talking to modules needs.

#include <string>
#include <utility>
#include <vector>

namespace kwomo {

struct Json {
    enum Kind { Null, Bool, Number, Text, List, Object } kind = Null;
    bool yes = false;
    double number = 0;
    std::string text;
    std::vector<Json> list;
    std::vector<std::pair<std::string, Json>> things;

    const Json* get(const char* key) const {     // null if it isn't there
        for (const auto& t : things) if (t.first == key) return &t.second;
        return nullptr;
    }
    std::string textOf(const char* key) const { const Json* j = get(key); return j && j->kind == Text ? j->text : ""; }
};

bool readJson(const std::string& s, Json& out);  // false unless all of it makes sense

// With the marks around it. A byte that isn't UTF-8, as in some old file names, goes as a lone \udcXX: Python's way,
// which os.fsencode turns back into the same byte.
std::string quoted(const std::string& s);

} // namespace kwomo
