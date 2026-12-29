#include "func_map_array_common.h"

namespace
{
   bool extract_map_key(const XPathVal &KeyArg, XPathVal &OutKey, const XPathContext &Context)
   {
      size_t count = for_sequence_length(KeyArg);
      if (count IS 0) return false;
      if (count > 1) {
         flag_xpath_unsupported(Context);
         return false;
      }

      auto key_value = atomise_sequence_item(KeyArg, 0);
      if ((key_value.Type IS XPVT::Map) or (key_value.Type IS XPVT::Array)) {
         flag_xpath_unsupported(Context);
         return false;
      }

      OutKey = std::move(key_value);
      return true;
   }

   std::shared_ptr<XPathMapStorage> clone_map_storage(const XPathVal &MapValue)
   {
      if ((MapValue.Type != XPVT::Map) or (!MapValue.map_storage)) {
         return std::make_shared<XPathMapStorage>();
      }
      return std::make_shared<XPathMapStorage>(*MapValue.map_storage);
   }
}

XPathVal XPathFunctionLibrary::function_map_entry(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XPathVal key;
   if (not extract_map_key(Args[0], key, Context)) {
      return make_map_result(std::make_shared<XPathMapStorage>());
   }

   auto storage = std::make_shared<XPathMapStorage>();
   put_map_entry(*storage, key, Args[1]);
   return make_map_result(std::move(storage));
}

XPathVal XPathFunctionLibrary::function_map_put(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XPathVal key;
   if (not extract_map_key(Args[1], key, Context)) return Args[0];

   auto storage = clone_map_storage(Args[0]);
   put_map_entry(*storage, key, Args[2]);
   return make_map_result(std::move(storage));
}

XPathVal XPathFunctionLibrary::function_map_get(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XPathVal key;
   if (not extract_map_key(Args[1], key, Context)) return XPathVal(kt::vector<XTag *>{});

   auto storage = (Args[0].Type IS XPVT::Map) ? Args[0].map_storage.get() : nullptr;
   auto entry = storage ? find_map_entry(*storage, key) : nullptr;
   if (!entry) return XPathVal(kt::vector<XTag *>{});

   return materialise_sequence_with_context(entry->value, Context);
}

XPathVal XPathFunctionLibrary::function_map_contains(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XPathVal key;
   if (not extract_map_key(Args[1], key, Context)) return XPathVal(false);

   auto storage = (Args[0].Type IS XPVT::Map) ? Args[0].map_storage.get() : nullptr;
   auto entry = storage ? find_map_entry(*storage, key) : nullptr;
   return XPathVal(entry != nullptr);
}

XPathVal XPathFunctionLibrary::function_map_size(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if ((Args[0].Type != XPVT::Map) or (!Args[0].map_storage)) return integer_result(0);
   return integer_result(double(Args[0].map_storage->size()));
}

XPathVal XPathFunctionLibrary::function_map_keys(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if ((Args[0].Type != XPVT::Map) or (!Args[0].map_storage)) return XPathVal(kt::vector<XTag *>{});

   SequenceBuilder builder;
   for (const auto &entry : Args[0].map_storage->entries) {
      append_value_to_sequence(map_entry_key(entry), builder);
   }

   return make_sequence_value(std::move(builder));
}

XPathVal XPathFunctionLibrary::function_map_merge(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   (void)Context;

   auto storage = std::make_shared<XPathMapStorage>();

   auto merge_single = [&](const XPathVal &Value) {
      if ((Value.Type != XPVT::Map) or (!Value.map_storage)) return;
      for (const auto &entry : Value.map_storage->entries) {
         auto target = find_map_entry(*storage, map_entry_key(entry));
         if (!target) {
            storage->entries.push_back(entry);
         }
         else {
            *target = entry;
         }
      }
   };

   for (const auto &arg : Args) {
      visit_sequence_values(arg, merge_single);
   }

   return make_map_result(std::move(storage));
}
