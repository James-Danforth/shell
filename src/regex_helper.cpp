#include "regex_helper.h"
#include <regex>
#include <string>

extern "C" {

int match_regex(const char *pattern, const char *text) {
    try {
        std::regex re(pattern, std::regex_constants::ECMAScript | std::regex_constants::icase);
        return std::regex_search(text, re) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

}
