/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#include "../defs.h"

//********************************************************************************************************************
// Tests for kt::wildcmp().

struct WildcardTest {
   std::string_view Wildcard;
   std::string_view String;
   bool Match;
   bool Case = false;
};

static constexpr WildcardTest glWildcardTests[] = {
   // Empty patterns and strings
   { "", "", true },
   { "", "abc", true },
   { "*", "", true },
   { "**", "", true },
   { "a", "", false },
   { "?", "", false },
   { "*a", "", false },

   // Names with more than one dot
   { "*.svgz", "photo.svgz", true },
   { "*.svgz", "photo.v2.svgz", true },
   { "*.svgz", "a.b.c.svgz", true },
   { "*.svgz", "photo.svgz.svgz", true },
   { "*.svgz", "photo.svgz.txt", false },
   { "*.svgz", "photo.v2.svg", false },
   { "*.svgz", ".svgz", true },
   { "*.svgz", "svgz", false },
   { "photo.*.svgz", "photo.v1.v2.svgz", true },

   // Repeated prefixes and multiple asterisks
   { "*ab", "aab", true },
   { "*ab", "abab", true },
   { "*ab", "aba", false },
   { "*aab", "aaaab", true },
   { "a*b", "abcb", true },
   { "a*b", "abc", false },
   { "*ab*cd", "aabacab.ccd", true },
   { "*ab*cd", "cdab", false },
   { "*ab*", "aab", true },
   { "a**b", "ab", true },
   { "abc*", "abc", true },

   // Question marks
   { "a?c", "abc", true },
   { "a?c", "ac", false },
   { "abc?", "abc", false },
   { "*?", "a", true },
   { "*?", "", false },
   { "*?b", "aab", true },
   { "*.v?.svgz", "photo.x.v2.svgz", true },

   // Escaped characters
   { "a\\*c", "a*c", true },
   { "a\\*c", "abc", false },
   { "a\\?c", "a?c", true },
   { "a\\?c", "abc", false },
   { "*\\*", "a*b*", true },
   { "*\\*", "a*b", false },
   { "a\\|b", "a|b", true },
   { "a\\|b", "b", false },
   { "a\\\\|b", "a\\", true },
   { "a\\\\|b", "b", true },
   { "a\\", "a\\", true },

   // Alternatives
   { "*.svg|*.svgz", "photo.svg", true },
   { "*.svg|*.svgz", "photo.svgz", true },
   { "*.svg|*.svgz", "photo.v2.svg", true },
   { "*.svg|*.svgz", "photo.v2.svgz", true },
   { "*.svg|*.svgz", "photo.v2.png", false },
   { "*ab*c|*x", "aabbc", true },
   { "abcd|ab", "ab", true },
   { "a|b|c", "c", true },
   { "a|b|c", "d", false },
   { "a|b", "ab", false },
   { "a|*", "", true },
   { "|a", "", true },
   { "a|", "a", true },
   { "a|", "a|", true },
   { "a|", "b", false },

   // Case sensitivity
   { "*.SVGZ", "photo.v2.svgz", true },
   { "*.SVGZ", "photo.v2.svgz", false, true },
   { "*.svgz", "Photo.V2.svgz", true, true },
   { "*Ab", "abAb", true, true },
   { "\\A", "a", true },
   { "\\A", "a", false, true }
};

//********************************************************************************************************************

void strings_unit_tests(int &Passed, int &Total)
{
   kt::Log log("Strings");

   for (auto &test : glWildcardTests) {
      Total++;
      if (kt::wildcmp(test.Wildcard, test.String, test.Case) IS test.Match) Passed++;
      else log.warning("wildcmp(\"%.*s\", \"%.*s\", %d) did not return %d.", int(test.Wildcard.size()),
         test.Wildcard.data(), int(test.String.size()), test.String.data(), test.Case, test.Match);
   }
}
