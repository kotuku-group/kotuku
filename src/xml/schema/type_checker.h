// Validates XPath values and XML elements against schema descriptors.

#pragma once

#include "schema_parser.h"
#include <string>

namespace xml::schema
{
   class TypeChecker
   {
      private:
      SchemaTypeRegistry * registry_ref;
      std::string * error_sink;
      mutable std::string last_error_message;

      void assign_error(std::string Message) const;

      public:
      explicit TypeChecker(SchemaTypeRegistry &Registry, std::string *ErrorSink = nullptr);

      void clear_error() const;
      [[nodiscard]] const std::string & last_error() const;

      [[nodiscard]] bool validate_value(const XPathVal &Value, const SchemaTypeDescriptor &Descriptor) const;
      [[nodiscard]] bool validate_element(const XTag &Tag, const ElementDescriptor &Descriptor) const;
      [[nodiscard]] SchemaTypeRegistry & registry() const;
   };
}
