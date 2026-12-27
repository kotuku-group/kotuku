/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#include "../defs.h"

//********************************************************************************************************************
// GetGroupFromIndex returns a view into the group name.  Moving "BC" over "A" can change that view to "B".

static bool delete_group_by_view()
{
   objConfig::create config = { fl::Flags(CNF::NEW) };
   if (not config.ok()) return false;

   for (auto name : { "A", "BC", "B" }) {
      if (config->write(name, "Name", name) != ERR::Okay) return false;
   }

   std::string_view group;
   if (config->getGroupFromIndex(0, &group) != ERR::Okay) return false;
   if (config->deleteGroup(group) != ERR::Okay) return false;

   const auto &groups = config->Groups;
   return (groups.size() IS 2) and (groups[0].first IS "BC") and (groups[1].first IS "B");
}

//********************************************************************************************************************

void config_unit_tests(int &Passed, int &Total)
{
   Total++;
   if (delete_group_by_view()) Passed++;
   else kt::Log("Config").warning("Deleting a group by its borrowed name failed to preserve the other groups.");
}
