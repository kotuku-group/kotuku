// schema_types.cpp - Provides the backing logic for schema type descriptors and their registry,
// modelling the primitive, derived, and user-defined datatypes referenced by XML Schema documents.
// The functions here create descriptors, maintain inheritance relationships, and expose coercion
// helpers so that other parts of the XML stack can interpret values in the context of XSD typing
// rules.

#include "schema_types.h"
#include "../xml.h"

namespace xml::schema
{
   namespace
   {
      constexpr std::string_view xml_schema_namespace_uri("http://www.w3.org/2001/XMLSchema");
      constexpr std::string_view xpath_functions_namespace_uri("http://www.w3.org/2005/xpath-functions");

      [[nodiscard]] std::string make_expanded_key(std::string_view NamespaceURI, std::string_view LocalName)
      {
         if (LocalName.empty()) return std::string();
         std::string key;
         key.reserve(NamespaceURI.size() + LocalName.size() + 1);
         key.append(NamespaceURI);
         key.push_back('\x1F');
         key.append(LocalName);
         return key;
      }

      // Tests whether the provided schema type represents a string-like value.

      constexpr bool is_schema_string(SchemaType Type) noexcept
      {
         switch (Type) {
            case SchemaType::XPathString:
            case SchemaType::XSString:
            case SchemaType::XSNormalizedString:
            case SchemaType::XSToken:
            case SchemaType::XSLanguage:
            case SchemaType::XSNMTOKEN:
            case SchemaType::XSName:
            case SchemaType::XSNCName:
            case SchemaType::XSID:
            case SchemaType::XSIDREF:
            case SchemaType::XSENTITY:
            case SchemaType::XSAnyURI:
            case SchemaType::XSUntypedAtomic:
               return true;
            default:
               return false;
         }
      }

      // Tests whether the provided schema type represents a numeric value category.

      constexpr bool is_schema_numeric(SchemaType Type) noexcept
      {
         switch (Type) {
            case SchemaType::XPathNumber:
            case SchemaType::XSDecimal:
            case SchemaType::XSFloat:
            case SchemaType::XSDouble:
            case SchemaType::XSInteger:
            case SchemaType::XSNonPositiveInteger:
            case SchemaType::XSNegativeInteger:
            case SchemaType::XSLong:
            case SchemaType::XSInt:
            case SchemaType::XSShort:
            case SchemaType::XSByte:
            case SchemaType::XSNonNegativeInteger:
            case SchemaType::XSUnsignedLong:
            case SchemaType::XSUnsignedInt:
            case SchemaType::XSUnsignedShort:
            case SchemaType::XSUnsignedByte:
            case SchemaType::XSPositiveInteger:
               return true;
            default:
               return false;
         }
      }
   }

   SchemaTypeDescriptor::SchemaTypeDescriptor(SchemaType Type, std::string Name, std::string NamespaceURI,
      std::string LocalName, std::shared_ptr<SchemaTypeDescriptor> Base)
      : base_type(Base),
        schema_type(Type), type_name(std::move(Name)), namespace_uri(std::move(NamespaceURI)),
        local_name(std::move(LocalName))
   {
      if (local_name.empty()) local_name = type_name;
   }

   std::shared_ptr<SchemaTypeDescriptor> SchemaTypeDescriptor::base() const
   {
      return base_type.lock();
   }

   // Determines whether the descriptor ultimately derives from the requested schema type.

   bool SchemaTypeDescriptor::is_derived_from(SchemaType Target) const
   {
      if (schema_type IS Target) return true;
      if (Target IS SchemaType::XSAnyType) return true;

      if (auto Parent = base_type.lock()) {
         return Parent->is_derived_from(Target);
      }

      return false;
   }

   // Reports whether the descriptor can legally coerce values into the requested type.

   bool SchemaTypeDescriptor::can_coerce_to(SchemaType Target) const
   {
      if (schema_type IS Target) return true;
      if (Target IS SchemaType::XSAnyType) return true;

      if (is_schema_numeric(schema_type) and is_schema_numeric(Target)) return true;
      if (is_schema_string(Target)) return true;

      if (auto Parent = base_type.lock()) {
         return Parent->can_coerce_to(Target);
      }

      return false;
   }

   // Converts an XPath value into the requested schema type when permitted.

   XPathVal SchemaTypeDescriptor::coerce_value(const XPathVal &Value, SchemaType Target) const
   {
      if ((schema_type IS Target) or (Target IS SchemaType::XSAnyType)) return Value;

      if ((Target IS SchemaType::XPathBoolean) or (Target IS SchemaType::XSBoolean)) {
         return XPathVal(Value.to_boolean());
      }
      else if (is_schema_numeric(Target)) {
         return XPathVal(Value.to_number());
      }
      else if (is_schema_string(Target)) {
         return XPathVal(Value.to_string());
      }
      else return Value;
   }

   SchemaTypeRegistry::SchemaTypeRegistry()
   {
      register_builtin_types();
   }

   // Registers a descriptor for the given type if one does not already exist.

   std::shared_ptr<SchemaTypeDescriptor> SchemaTypeRegistry::register_descriptor(SchemaType Type, std::string Name,
      std::string NamespaceURI, std::string LocalName, std::shared_ptr<SchemaTypeDescriptor> Base)
   {
      if (auto existing = find_descriptor(Type)) return existing;

      auto descriptor = std::make_shared<SchemaTypeDescriptor>(Type, std::move(Name), std::move(NamespaceURI),
         std::move(LocalName), std::move(Base));
      descriptors_by_type.emplace(Type, descriptor);
      descriptors_by_name.emplace(descriptor->type_name, descriptor);

      auto expanded_key = make_expanded_key(descriptor->namespace_uri, descriptor->local_name);
      if (!expanded_key.empty()) descriptors_by_expanded_name.emplace(expanded_key, descriptor);
      return descriptor;
   }

   std::shared_ptr<SchemaTypeDescriptor> SchemaTypeRegistry::find_descriptor(SchemaType Type) const
   {
      auto Iter = descriptors_by_type.find(Type);
      if (Iter != descriptors_by_type.end()) return Iter->second;
      return nullptr;
   }

   std::shared_ptr<SchemaTypeDescriptor> SchemaTypeRegistry::find_descriptor(std::string_view Name) const
   {
      auto Iter = descriptors_by_name.find(Name);
      if (Iter != descriptors_by_name.end()) return Iter->second;
      return nullptr;
   }

   std::shared_ptr<SchemaTypeDescriptor> SchemaTypeRegistry::find_descriptor(std::string_view NamespaceURI,
      std::string_view LocalName) const
   {
      auto expanded_key = make_expanded_key(NamespaceURI, LocalName);
      if (expanded_key.empty()) return nullptr;

      auto Iter = descriptors_by_expanded_name.find(expanded_key);
      if (Iter != descriptors_by_expanded_name.end()) return Iter->second;
      return nullptr;
   }

   bool SchemaTypeRegistry::namespace_contains_types(std::string_view NamespaceURI) const
   {
      if (NamespaceURI.empty()) return false;

      std::string key_prefix(NamespaceURI);
      key_prefix.push_back('\x1F');

      for (const auto &entry : descriptors_by_expanded_name) {
         if (entry.first.rfind(key_prefix, 0) IS 0) return true;
      }

      return false;
   }

   void SchemaTypeRegistry::clear()
   {
      descriptors_by_type.clear();
      descriptors_by_name.clear();
      descriptors_by_expanded_name.clear();
   }

   // Populates the registry with the built-in schema types recognised by Kotuku.

   void SchemaTypeRegistry::register_builtin_types()
   {
      clear();

      auto ns = std::string(xml_schema_namespace_uri);
      auto any_type = register_descriptor(SchemaType::XSAnyType, "xs:anyType", ns, "anyType");
      auto any_simple = register_descriptor(SchemaType::XSAnySimpleType, "xs:anySimpleType", ns, "anySimpleType",
         any_type);
      auto any_atomic = register_descriptor(SchemaType::XSAnyAtomicType, "xs:anyAtomicType", ns, "anyAtomicType",
         any_simple);
      register_descriptor(SchemaType::XSUntyped, "xs:untyped", ns, "untyped", any_type);
      register_descriptor(SchemaType::XSUntypedAtomic, "xs:untypedAtomic", ns, "untypedAtomic", any_atomic);

      register_descriptor(SchemaType::XPathNodeSet, "xpath:node-set", std::string(xpath_functions_namespace_uri),
         "node-set");
      register_descriptor(SchemaType::XPathBoolean, "xpath:boolean", std::string(xpath_functions_namespace_uri),
         "boolean");
      register_descriptor(SchemaType::XPathNumber, "xpath:number", std::string(xpath_functions_namespace_uri),
         "number");
      register_descriptor(SchemaType::XPathString, "xpath:string", std::string(xpath_functions_namespace_uri),
         "string");

      auto string_type = register_descriptor(SchemaType::XSString, "xs:string", ns, "string", any_atomic);
      auto norm_str_type = register_descriptor(SchemaType::XSNormalizedString, "xs:normalizedString", ns,
         "normalizedString", string_type);
      auto token_type = register_descriptor(SchemaType::XSToken, "xs:token", ns, "token", norm_str_type);
      register_descriptor(SchemaType::XSLanguage, "xs:language", ns, "language", token_type);
      register_descriptor(SchemaType::XSNMTOKEN, "xs:NMTOKEN", ns, "NMTOKEN", token_type);
      auto name_type = register_descriptor(SchemaType::XSName, "xs:Name", ns, "Name", token_type);
      auto nc_name_type = register_descriptor(SchemaType::XSNCName, "xs:NCName", ns, "NCName", name_type);
      register_descriptor(SchemaType::XSID, "xs:ID", ns, "ID", nc_name_type);
      register_descriptor(SchemaType::XSIDREF, "xs:IDREF", ns, "IDREF", nc_name_type);
      register_descriptor(SchemaType::XSENTITY, "xs:ENTITY", ns, "ENTITY", nc_name_type);

      register_descriptor(SchemaType::XSBoolean, "xs:boolean", ns, "boolean", any_atomic);
      auto decimal_type = register_descriptor(SchemaType::XSDecimal, "xs:decimal", ns, "decimal", any_atomic);
      register_descriptor(SchemaType::XSFloat, "xs:float", ns, "float", any_atomic);
      register_descriptor(SchemaType::XSDouble, "xs:double", ns, "double", any_atomic);

      auto duration_type = register_descriptor(SchemaType::XSDuration, "xs:duration", ns, "duration", any_atomic);
      register_descriptor(SchemaType::XSYearMonthDuration, "xs:yearMonthDuration", ns, "yearMonthDuration",
         duration_type);
      register_descriptor(SchemaType::XSDayTimeDuration, "xs:dayTimeDuration", ns, "dayTimeDuration",
         duration_type);

      register_descriptor(SchemaType::XSDateTime, "xs:dateTime", ns, "dateTime", any_atomic);
      register_descriptor(SchemaType::XSTime, "xs:time", ns, "time", any_atomic);
      register_descriptor(SchemaType::XSDate, "xs:date", ns, "date", any_atomic);
      register_descriptor(SchemaType::XSGYearMonth, "xs:gYearMonth", ns, "gYearMonth", any_atomic);
      register_descriptor(SchemaType::XSGYear, "xs:gYear", ns, "gYear", any_atomic);
      register_descriptor(SchemaType::XSGMonthDay, "xs:gMonthDay", ns, "gMonthDay", any_atomic);
      register_descriptor(SchemaType::XSGDay, "xs:gDay", ns, "gDay", any_atomic);
      register_descriptor(SchemaType::XSGMonth, "xs:gMonth", ns, "gMonth", any_atomic);

      register_descriptor(SchemaType::XSHexBinary, "xs:hexBinary", ns, "hexBinary", any_atomic);
      register_descriptor(SchemaType::XSBase64Binary, "xs:base64Binary", ns, "base64Binary", any_atomic);
      register_descriptor(SchemaType::XSAnyURI, "xs:anyURI", ns, "anyURI", any_atomic);

      auto integer_type = register_descriptor(SchemaType::XSInteger, "xs:integer", ns, "integer", decimal_type);
      auto non_pos_int = register_descriptor(SchemaType::XSNonPositiveInteger, "xs:nonPositiveInteger", ns,
         "nonPositiveInteger", integer_type);
      register_descriptor(SchemaType::XSNegativeInteger, "xs:negativeInteger", ns, "negativeInteger", non_pos_int);

      auto long_type = register_descriptor(SchemaType::XSLong, "xs:long", ns, "long", integer_type);
      auto int_type = register_descriptor(SchemaType::XSInt, "xs:int", ns, "int", long_type);
      auto short_type = register_descriptor(SchemaType::XSShort, "xs:short", ns, "short", int_type);
      register_descriptor(SchemaType::XSByte, "xs:byte", ns, "byte", short_type);

      auto non_neg_int = register_descriptor(SchemaType::XSNonNegativeInteger, "xs:nonNegativeInteger", ns,
         "nonNegativeInteger", integer_type);
      auto ulong_type = register_descriptor(SchemaType::XSUnsignedLong, "xs:unsignedLong", ns, "unsignedLong",
         non_neg_int);
      auto uint_type = register_descriptor(SchemaType::XSUnsignedInt, "xs:unsignedInt", ns, "unsignedInt",
         ulong_type);
      auto ushort_type = register_descriptor(SchemaType::XSUnsignedShort, "xs:unsignedShort", ns, "unsignedShort",
         uint_type);
      register_descriptor(SchemaType::XSUnsignedByte, "xs:unsignedByte", ns, "unsignedByte", ushort_type);
      register_descriptor(SchemaType::XSPositiveInteger, "xs:positiveInteger", ns, "positiveInteger", non_neg_int);

      register_descriptor(SchemaType::XSQName, "xs:QName", ns, "QName", any_atomic);
   }

   SchemaTypeRegistry & registry()
   {
      static SchemaTypeRegistry global_registry;
      return global_registry;
   }

   bool is_numeric(SchemaType Type) noexcept
   {
      return is_schema_numeric(Type);
   }

   bool is_string_like(SchemaType Type) noexcept
   {
      return is_schema_string(Type);
   }

   bool is_duration(SchemaType Type) noexcept
   {
      switch (Type) {
         case SchemaType::XSDuration:
         case SchemaType::XSYearMonthDuration:
         case SchemaType::XSDayTimeDuration:
            return true;
         default:
            return false;
      }
   }

   bool is_date_or_time(SchemaType Type) noexcept
   {
      switch (Type) {
         case SchemaType::XSDate:
         case SchemaType::XSTime:
         case SchemaType::XSDateTime:
         case SchemaType::XSGYearMonth:
         case SchemaType::XSGYear:
         case SchemaType::XSGMonthDay:
         case SchemaType::XSGDay:
         case SchemaType::XSGMonth:
            return true;
         default:
            return false;
      }
   }

   // Maps an XPath runtime value type onto the corresponding schema type.
   SchemaType schema_type_for_xpath(XPVT Type) noexcept
   {
      switch (Type) {
         case XPVT::NodeSet:  return SchemaType::XPathNodeSet;
         case XPVT::Boolean:  return SchemaType::XPathBoolean;
         case XPVT::Number:   return SchemaType::XPathNumber;
         case XPVT::String:   return SchemaType::XPathString;
         case XPVT::Date:     return SchemaType::XSDate;
         case XPVT::Time:     return SchemaType::XSTime;
         case XPVT::DateTime: return SchemaType::XSDateTime;
         case XPVT::Map:
         case XPVT::Array:
            return SchemaType::XPathString;
      }

      return SchemaType::XPathString;
   }
}
