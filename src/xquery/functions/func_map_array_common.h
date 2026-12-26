#pragma once

#include <memory>
#include "func_common.h"

inline void flag_xpath_unsupported(const XPathContext &Context)
{
   if (Context.expression_unsupported) *Context.expression_unsupported = true;
}

template <typename Callback>
inline void visit_sequence_values(const XPathVal &Value, Callback &&Fn)
{
   if ((Value.Type IS XPVT::NodeSet) and (!Value.node_set_composite_values.empty())) {
      for (const auto &stored : Value.node_set_composite_values) {
         if (!stored) continue;
         XPathVal clone(*stored);
         visit_sequence_values<Callback>(clone, Fn);
      }
      return;
   }

   Fn(Value);
}

inline XPathVal materialise_sequence_with_context(const XPathValueSequence &Sequence, const XPathContext &Context)
{
   if (Context.eval) return Context.eval->materialise_sequence_value(Sequence);
   return restore_sequence_item(Sequence);
}

//********************************************************************************************************************
// Expand array members in order. Pass the original sequence and index to preserve node identity, attributes
// and schema annotations until the caller constructs a node or atomises the item.

template<typename Visitor>
bool visit_expanded_items(const XPathVal &Value, const XPathContext &Context, const Visitor &Visit,
   std::string_view MapError = "FOTY0013: Cannot atomise a map.")
{
   for (size_t i = 0, count = for_sequence_length(Value); i < count; ++i) {
      const auto &items = Value.node_set_composite_values;
      const XPathValue *item = (i < items.size()) and items[i] ? items[i].get() : &Value;
      if (item->Type IS XPVT::Map) {
         record_function_error(Context, MapError);
         return false;
      }
      if (item->Type IS XPVT::Array) {
         if (not item->array_storage) continue;
         const auto &members = item->array_storage->members;
         if (Context.eval and not Context.eval->charge_sandbox_steps(members.size())) return false;
         for (const auto &member : members) {
            auto sequence = materialise_sequence_with_context(member, Context);
            if (not visit_expanded_items(sequence, Context, Visit, MapError)) return false;
         }
      }
      else if (not Visit(Value, i)) return false;
   }
   return true;
}

//********************************************************************************************************************

inline XPathVal make_map_result(std::shared_ptr<XPathMapStorage> Storage)
{
   XPathVal result;
   result.Type = XPVT::Map;
   result.map_storage = std::move(Storage);
   return result;
}

inline XPathVal make_array_result(std::shared_ptr<XPathArrayStorage> Storage)
{
   XPathVal result;
   result.Type = XPVT::Array;
   result.array_storage = std::move(Storage);
   return result;
}
