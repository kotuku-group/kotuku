// AST Builder - Statement Parsers
// Copyright © 2025-2026 Paul Manias
//
// This file contains parsers for statement constructs:
// - Local/global variable declarations
// - Function declarations
// - Control flow statements (if, while, repeat, do)
// - Defer statements
// - Return statements
// - Expression statements

//********************************************************************************************************************
// Parses an explicit local variable declaration, local function statement, or local thunk function statement.

ParserResult<StmtNodePtr> AstBuilder::parse_explicit_local_declaration()
{
   Token local_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // Consume the 'local' keyword

   if (this->ctx.check(TokenKind::Enum)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Local enum declarations are not supported");
   }

   bool is_thunk = false;
   if (this->ctx.check(TokenKind::ThunkToken)) {
      is_thunk = true;
      this->ctx.tokens().advance();
   }

   if (this->ctx.check(TokenKind::Function) or is_thunk) {
      if (not is_thunk) this->ctx.tokens().advance();

      auto binding = this->parse_function_binding(is_thunk);
      if (not binding.ok()) return ParserResult<StmtNodePtr>::failure(binding.error_ref());

      Token function_token = local_token;  // Use local_token as span start
      auto name_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not name_token.ok()) return ParserResult<StmtNodePtr>::failure(name_token.error_ref());
      if (this->is_module_namespace_name(name_token.value_ref().identifier())) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token.value_ref(),
            "Module namespaces cannot be declared as functions");
      }

      GCstr *funcname = name_token.value_ref().identifier();
      auto fn = this->parse_function_literal(function_token, is_thunk, funcname, std::move(binding.value_ref()));
      if (not fn.ok()) return ParserResult<StmtNodePtr>::failure(fn.error_ref());

      ExprNodePtr function_expr = std::move(fn.value_ref());
      auto stmt = std::make_unique<StmtNode>(AstNodeKind::LocalFunctionStmt,
         this->span_from(local_token, name_token.value_ref()));
      LocalFunctionStmtPayload payload(make_identifier(name_token.value_ref()), move_function_payload(function_expr));
      stmt->data = std::move(payload);
      return ParserResult<StmtNodePtr>::success(std::move(stmt));
   }

   return this->parse_local_name_list(local_token, false);
}

//********************************************************************************************************************
// Parses a bare annotated name list.  Type-only syntax produces an assignment; declaration attributes retain the
// legacy LocalDeclStmt representation and diagnostics.

ParserResult<StmtNodePtr> AstBuilder::parse_bare_annotated_assignment()
{
   return this->parse_local_name_list(this->ctx.tokens().current(), true);
}

//********************************************************************************************************************
// Parses the name list and optional initialiser shared by explicit locals and bare annotated syntax.

ParserResult<StmtNodePtr> AstBuilder::parse_local_name_list(const Token &StartToken, bool BareAnnotatedSyntax)
{
   auto names = this->parse_name_list();
   if (not names.ok()) return ParserResult<StmtNodePtr>::failure(names.error_ref());

   ExprNodeList values;
   AssignmentOperator assign_op = AssignmentOperator::Plain;

   // Check for plain = or conditional ?=/??= assignment

   if (this->ctx.match(TokenKind::Equals).ok()) {
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }
   else if (this->ctx.match(TokenKind::CompoundIfEmpty).ok()) {
      assign_op = AssignmentOperator::IfEmpty;
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }
   else if (this->ctx.match(TokenKind::CompoundIfNil).ok()) {
      assign_op = AssignmentOperator::IfNil;
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }

   // Check if any trailing expressions beyond the name count are bare identifiers,
   // and if so, convert them to additional variable names.

   auto &name_list = names.value_ref();
   size_t name_count = name_list.size();

   if (values.size() > name_count) {
      for (size_t i = name_count; i < values.size(); ++i) {
         ExprNodePtr& expr = values[i];
         if (expr and expr->kind IS AstNodeKind::IdentifierExpr) {
            auto* name_ref = std::get_if<NameRef>(&expr->data);
            if (name_ref) { // Convert this identifier expression to a variable name
               if (name_ref->identifier.is_future_reserved) {
                  return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier,
                     Token::from_span(name_ref->identifier.span, TokenKind::Identifier),
                     future_reserved_variable_message(name_ref->identifier));
               }
               name_list.push_back(name_ref->identifier);
            }
         }
         else { // Non-identifier expression in trailing position - this is an error
            return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, this->ctx.tokens().current(),
               "Expected identifier after values in local declaration");
         }
      }

      // Remove the converted identifiers from the values list
      values.resize(name_count);
   }

   auto view = std::find_if(name_list.begin(), name_list.end(), [](const Identifier &Identifier) {
      return Identifier.has_view;
   });

   if (view != name_list.end()) {
      if (name_list.size() != 1) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(view->span, TokenKind::Identifier),
            "A <view> declaration requires exactly one local name");
      }

      if (values.empty() or assign_op != AssignmentOperator::Plain) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(view->span, TokenKind::Identifier),
            "A <view> local requires an initialiser");
      }

      if (view->has_close or view->has_const) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(view->span, TokenKind::Identifier),
            "The <view> attribute cannot be combined with <close> or <const>");
      }
   }

   if (BareAnnotatedSyntax) {
      bool has_declaration_attribute = std::ranges::any_of(name_list, [](const Identifier &Identifier) {
         return Identifier.has_close or Identifier.has_const or Identifier.has_view or Identifier.has_weak;
      });

      if (not has_declaration_attribute) {
         ExprNodeList targets;
         targets.reserve(name_list.size());
         for (Identifier &identifier : name_list) {
            NameRef reference;
            reference.identifier = std::move(identifier);
            targets.push_back(make_identifier_expr(reference.identifier.span, reference));
         }

         Token assignment_token = Token::from_span(StartToken.span(), TokenKind::Equals);
         return this->make_assignment_statement(
            assignment_token, assign_op, std::move(targets), std::move(values));
      }
   }

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::LocalDeclStmt, StartToken.span());
   stmt->data.emplace<LocalDeclStmtPayload>(assign_op, std::move(name_list), std::move(values));
   std::get<LocalDeclStmtPayload>(stmt->data).implicit_declaration = BareAnnotatedSyntax;
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses global variable declarations, forcing variables to be stored in the global table.

ParserResult<StmtNodePtr> AstBuilder::parse_global()
{
   Token global_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();

   if (this->ctx.check(TokenKind::Enum)) {
      return this->parse_enum(global_token);
   }

   // Handle `global function name()` and `global thunk name()` syntax

   bool is_thunk = false;
   if (this->ctx.check(TokenKind::ThunkToken)) {
      is_thunk = true;
      this->ctx.tokens().advance();
   }

   if (this->ctx.check(TokenKind::Function) or is_thunk) {
      if (not is_thunk) this->ctx.tokens().advance();

      auto binding = this->parse_function_binding(is_thunk);
      if (not binding.ok()) return ParserResult<StmtNodePtr>::failure(binding.error_ref());

      Token function_token = global_token;
      auto name_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not name_token.ok()) return ParserResult<StmtNodePtr>::failure(name_token.error_ref());
      if (this->is_module_namespace_name(name_token.value_ref().identifier())) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token.value_ref(),
            "Module namespaces cannot be declared as functions");
      }
      GCstr *funcname = name_token.value_ref().identifier();
      auto fn = this->parse_function_literal(function_token, is_thunk, funcname, std::move(binding.value_ref()));
      if (not fn.ok()) return ParserResult<StmtNodePtr>::failure(fn.error_ref());
      ExprNodePtr function_expr = std::move(fn.value_ref());

      // Build a FunctionStmt with a simple name path (will store to global)

      auto stmt = std::make_unique<StmtNode>(AstNodeKind::FunctionStmt, this->span_from(global_token, name_token.value_ref()));
      FunctionNamePath name;
      // The binding category is intrinsic to this syntax and must not depend on the optional type-analysis pass.
      Identifier declaration = make_identifier(name_token.value_ref());
      declaration.global_contract_type = TiriType::Func;
      declaration.global_contract_object_class_id = CLASSID::NIL;
      declaration.global_contract_struct_def = nullptr;
      declaration.global_contract_array_element = {};
      declaration.global_contract_policy = GlobalContractPolicy::Enforced;
      name.segments.push_back(std::move(declaration));
      name.is_explicit_global = true;  // Mark as explicitly global
      FunctionStmtPayload payload(std::move(name), move_function_payload(function_expr));
      stmt->data = std::move(payload);
      return ParserResult<StmtNodePtr>::success(std::move(stmt));
   }

   auto names = this->parse_name_list();
   if (not names.ok()) return ParserResult<StmtNodePtr>::failure(names.error_ref());

   for (const Identifier &identifier : names.value_ref()) {
      if (identifier.has_weak) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(identifier.span, TokenKind::Identifier),
            "The <weak> attribute is only valid on local declarations");
      }
      if (identifier.has_view) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(identifier.span, TokenKind::Identifier),
            "The <view> attribute is only valid on local declarations");
      }
   }

   ExprNodeList values;
   AssignmentOperator assign_op = AssignmentOperator::Plain;

   // Check for plain = or conditional ?=/??= assignment
   if (this->ctx.match(TokenKind::Equals).ok()) {
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }
   else if (this->ctx.match(TokenKind::CompoundIfEmpty).ok()) {
      assign_op = AssignmentOperator::IfEmpty;
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }
   else if (this->ctx.match(TokenKind::CompoundIfNil).ok()) {
      assign_op = AssignmentOperator::IfNil;
      auto rhs = this->parse_expression_list();
      if (not rhs.ok()) return ParserResult<StmtNodePtr>::failure(rhs.error_ref());
      values = std::move(rhs.value_ref());
   }

   // Check if any trailing expressions beyond the name count are bare identifiers,
   // and if so, convert them to additional variable names.

   auto& name_list = names.value_ref();
   size_t name_count = name_list.size();

   if (values.size() > name_count) {
      for (size_t i = name_count; i < values.size(); ++i) {
         ExprNodePtr& expr = values[i];
         if (expr and expr->kind IS AstNodeKind::IdentifierExpr) {
            if (auto *name_ref = std::get_if<NameRef>(&expr->data)) {
               // Convert this identifier expression to a variable name
               if (name_ref->identifier.is_future_reserved) {
                  return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier,
                     Token::from_span(name_ref->identifier.span, TokenKind::Identifier),
                     future_reserved_variable_message(name_ref->identifier));
               }
               name_list.push_back(name_ref->identifier);
            }
         }
         else {
            // Non-identifier expression in trailing position - this is an error
            return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, this->ctx.tokens().current(),
               "Expected identifier after values in global declaration");
         }
      }
      // Remove the converted identifiers from the values list
      values.resize(name_count);
   }

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::GlobalDeclStmt, global_token.span());
   GlobalDeclStmtPayload payload(assign_op, std::move(name_list), std::move(values));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses extern symbol declarations.  Extern names are not emitted as variables; they only suppress strict
// undefined-identifier checks for symbols supplied by another parsed file or runtime host.

ParserResult<StmtNodePtr> AstBuilder::parse_extern()
{
   Token extern_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();

   if (this->ctx.check(TokenKind::Multiply)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Extern wildcard '*' is not supported; list external symbols by name");
   }

   auto names = this->parse_name_list();
   if (not names.ok()) return ParserResult<StmtNodePtr>::failure(names.error_ref());

   if (this->ctx.check(TokenKind::Equals) or token_to_assignment_op(this->ctx.tokens().current().kind()).has_value()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Extern declarations cannot have an initialiser");
   }

   for (const Identifier &identifier : names.value_ref()) {
      if (identifier.is_blank) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier,
            Token::from_span(identifier.span, TokenKind::Identifier), "extern declarations require named symbols");
      }

      if (identifier.type != TiriType::Unknown or identifier.has_const or identifier.has_close or
          identifier.has_view or identifier.has_weak) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
            Token::from_span(identifier.span, TokenKind::Identifier),
            "Extern declarations cannot have type annotations or attributes");
      }
   }

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::ExternStmt, extern_token.span());
   ExternDeclStmtPayload payload(std::move(names.value_ref()));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses top-level enum declarations and registers their generated constants for compile-time substitution.

struct EnumConstantDecl {
   std::string name;
   int64_t value = 0;
   SourceSpan span{};
};

static bool is_uppercase_enum_name(GCstr *Symbol)
{
   if (not Symbol or Symbol->len IS 0) return false;

   CSTRING text = strdata(Symbol);
   unsigned char first = (unsigned char)text[0];
   if (not std::isupper(int(first))) return false;

   for (size_t i = 1; i < Symbol->len; ++i) {
      unsigned char c = (unsigned char)text[i];
      if (std::isupper(int(c)) or std::isdigit(int(c)) or c IS '_') continue;
      return false;
   }
   return true;
}

// Enables lexer comment capture for the lifetime of a struct declaration.  Comments are only of interest inside a
// declaration body, so capture is switched off (and the buffer released) as soon as parsing leaves it.

struct CommentCaptureGuard {
   LexState &lex;

   explicit CommentCaptureGuard(LexState &Lex) : lex(Lex) {
      lex.comments.clear();
      lex.capture_comments = true;
   }

   ~CommentCaptureGuard() {
      lex.capture_comments = false;
      lex.comments.clear();
      lex.comments.shrink_to_fit();
   }

   CommentCaptureGuard(const CommentCaptureGuard &) = delete;
   CommentCaptureGuard & operator=(const CommentCaptureGuard &) = delete;
};

ParserResult<StmtNodePtr> AstBuilder::parse_struct_declaration()
{
   Token struct_token = this->ctx.tokens().current();
   if (not this->at_top_level()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, struct_token,
         "Struct declarations are only allowed at top-level scope");
   }
   this->ctx.tokens().advance();

   auto name_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
   if (not name_token.ok()) return ParserResult<StmtNodePtr>::failure(name_token.error_ref());
   GCstr *name_symbol = name_token.value_ref().identifier();
   std::string struct_name(strdata(name_symbol), name_symbol->len);
   if (this->ctx.check(TokenKind::LeftBrace)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Struct declarations use 'end' termination; braces are reserved for struct<Name> { ... } construction");
   }

   // Capture comments for the body only.  The statement dispatcher peeks through the declaration name, so nothing
   // before this point could have been captured anyway.

   CommentCaptureGuard comment_capture(this->ctx.lex());

   // Tooling metadata (field display types, doc comments, spans) is only captured for documentation-processing
   // parses such as debug.validate(source, { symbols = true }); normal compiles skip the collection entirely.

   lua_State &lua_ref = this->ctx.lua();
   bool collect_meta = lua_ref.script and ((lua_ref.script->Flags & SCF::PROCESS_DOC) != SCF::NIL);
   LexState::StructDeclarationMetadata meta;
   if (collect_meta) {
      meta.name = struct_name;
      meta.keyword_span = struct_token.span();
      meta.name_span = name_token.value_ref().span();
   }

   struct_record record(struct_name);
   record.DeclarationLine = struct_token.span().line.lineNumber();
   if (auto source_symbol = this->current_source_file()) {
      record.DeclarationSource.assign(strdata(source_symbol), source_symbol->len);
   }

   while (not this->ctx.check(TokenKind::EndToken)) {
      if (this->ctx.check(TokenKind::EndOfFile)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedEndOfFile, struct_token,
            "Unterminated struct declaration");
      }

      auto field_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not field_token.ok()) return ParserResult<StmtNodePtr>::failure(field_token.error_ref());
      GCstr *field_symbol = field_token.value_ref().identifier();
      std::string field_name(strdata(field_symbol), field_symbol->len);
      for (const auto &existing : record.Fields) {
         if (existing.Name IS field_name) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, field_token.value_ref(),
               std::format("Struct field '{}' is declared more than once", field_name));
         }
      }

      auto colon = this->ctx.consume(TokenKind::Colon, ParserErrorCode::ExpectedToken);
      if (not colon.ok()) return ParserResult<StmtNodePtr>::failure(colon.error_ref());

      Token type_token = this->ctx.tokens().current();
      bool array_type = type_token.kind() IS TokenKind::ArrayTyped;
      bool struct_typed = type_token.kind() IS TokenKind::StructTyped;
      ArrayTypedSize array_dimension = array_type ? this->ctx.lex().array_typed_size : ArrayTypedSize::absent();

      if (array_type or struct_typed) this->ctx.tokens().advance();
      else {
         auto type_result = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
         if (not type_result.ok()) return ParserResult<StmtNodePtr>::failure(type_result.error_ref());
         type_token = type_result.value_ref();
      }

      GCstr *type_symbol = (array_type or struct_typed) ? type_token.payload().as_string() : type_token.identifier();
      std::string_view type_name = array_type ? std::string_view("array") :
         struct_typed ? std::string_view("struct") :
         std::string_view(strdata(type_symbol), type_symbol->len);

      struct_field field;
      field.Name = field_name;
      field.ArraySize = 0;
      bool dynamic_array = false;
      std::string type_display;  // Display spelling of the type for tooling metadata, e.g. 'obj<NetSocket>'
      if (type_name IS "array") {
         dynamic_array = true;
         if (not array_dimension.is_absent()) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, type_token,
               "Dynamically sized struct array fields cannot declare a dimension");
         }
         std::string_view element_name(strdata(type_symbol), type_symbol->len);

         if (element_name IS "bool") { field.Type = FD_BYTE; field.NativeType = NativeStructType::Bool; }
         else if (element_name IS "char") { field.Type = FD_BYTE|FD_CUSTOM; field.NativeType = NativeStructType::Char; }
         else if (element_name IS "byte" or element_name IS "uint8") {
            field.Type = FD_BYTE; field.NativeType = NativeStructType::UInt8;
         }
         else if (element_name IS "int8") { field.Type = FD_BYTE; field.NativeType = NativeStructType::Int8; }
         else if (element_name IS "int16") { field.Type = FD_WORD; field.NativeType = NativeStructType::Int16; }
         else if (element_name IS "uint16") {
            field.Type = FD_WORD|FD_UNSIGNED; field.NativeType = NativeStructType::UInt16;
         }
         else if (element_name IS "int") {
            field.Type = FD_INT; field.NativeType = NativeStructType::Int32;
         }
         else if (element_name IS "uint") {
            field.Type = FD_INT|FD_UNSIGNED; field.NativeType = NativeStructType::UInt32;
         }
         else if (element_name IS "int64") { field.Type = FD_INT64; field.NativeType = NativeStructType::Int64; }
         else if (element_name IS "uint64") {
            field.Type = FD_INT64|FD_UNSIGNED; field.NativeType = NativeStructType::UInt64;
         }
         else if (element_name IS "float") { field.Type = FD_FLOAT; field.NativeType = NativeStructType::Float; }
         else if (element_name IS "double") { field.Type = FD_DOUBLE; field.NativeType = NativeStructType::Double; }
         else if (element_name IS "str") {
            field.Type = FD_STRING; field.NativeType = NativeStructType::String;
         }
         else if (element_name.starts_with("struct<") and element_name.ends_with(">")) {
            std::string_view reference_name = element_name.substr(7, element_name.size() - 8);
            auto referenced = find_struct(&this->ctx.lua(), reference_name);
            if (not referenced) {
               return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, type_token,
                  std::format("Unknown struct name '{}'; declarations must precede use", reference_name));
            }
            field.Type = FD_STRUCT;
            field.NativeType = NativeStructType::Struct;
            field.StructRef = struct_key(reference_name);
            field.StructDefinition = referenced;
         }
         else if (element_name IS "array") {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, type_token,
               "Nested array fields are not supported");
         }
         else if (element_name IS "cstr" or element_name IS "ptr" or element_name IS "obj" or
               element_name IS "func") {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, type_token,
               std::format("array<{}> fields cannot own this element type", element_name));
         }
         else {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, type_token,
               std::format("Unknown array element type '{}'", element_name));
         }

         field.Type |= FD_VECTOR;
         if (field.Type & FD_STRING) field.Type |= FD_CPP;
         field.ArraySize = 1;
         type_display = std::format("array<{}>", element_name);
      }
      else if (struct_typed) {
         // Embedded struct reference in the single-token struct<Name> form
         std::string_view reference_name(strdata(type_symbol), type_symbol->len);
         auto referenced = find_struct(&this->ctx.lua(), reference_name);
         if (not referenced) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, type_token,
               std::format("Unknown struct name '{}'; declarations must precede use", reference_name));
         }
         field.Type = FD_STRUCT;
         field.NativeType = NativeStructType::Struct;
         field.StructRef = struct_key(reference_name);
         field.StructDefinition = referenced;
         type_display = std::format("struct<{}>", reference_name);
      }
      else if (type_name IS "bool") { field.Type = FD_BYTE; field.NativeType = NativeStructType::Bool; }
      else if (type_name IS "char") { field.Type = FD_BYTE|FD_CUSTOM; field.NativeType = NativeStructType::Char; }
      else if (type_name IS "byte" or type_name IS "uint8") {
         field.Type = FD_BYTE; field.NativeType = NativeStructType::UInt8;
      }
      else if (type_name IS "int8") { field.Type = FD_BYTE; field.NativeType = NativeStructType::Int8; }
      else if (type_name IS "int16") { field.Type = FD_WORD; field.NativeType = NativeStructType::Int16; }
      else if (type_name IS "uint16") {
         field.Type = FD_WORD|FD_UNSIGNED; field.NativeType = NativeStructType::UInt16;
      }
      else if (type_name IS "int") {
         field.Type = FD_INT; field.NativeType = NativeStructType::Int32;
      }
      else if (type_name IS "uint") {
         field.Type = FD_INT|FD_UNSIGNED; field.NativeType = NativeStructType::UInt32;
      }
      else if (type_name IS "int64") { field.Type = FD_INT64; field.NativeType = NativeStructType::Int64; }
      else if (type_name IS "uint64") {
         field.Type = FD_INT64|FD_UNSIGNED; field.NativeType = NativeStructType::UInt64;
      }
      else if (type_name IS "float") { field.Type = FD_FLOAT; field.NativeType = NativeStructType::Float; }
      else if (type_name IS "double") { field.Type = FD_DOUBLE; field.NativeType = NativeStructType::Double; }
      else if (type_name IS "str") {
         field.Type = FD_STRING|FD_CPP; field.NativeType = NativeStructType::String;
      }
      else if (type_name IS "cstr") { field.Type = FD_STRING; field.NativeType = NativeStructType::CStr; }
      else if (type_name IS "func") { field.Type = FD_FUNCTION; field.NativeType = NativeStructType::Function; }
      else if (type_name IS "obj") {
         field.Type = FD_OBJECT; field.NativeType = NativeStructType::Object;
         if (this->ctx.match(TokenKind::Less).ok()) {
            auto class_name = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
            if (not class_name.ok()) return ParserResult<StmtNodePtr>::failure(class_name.error_ref());
            GCstr *class_symbol = class_name.value_ref().identifier();
            std::string_view class_view(strdata(class_symbol), class_symbol->len);
            field.ObjectClassID = CLASSID(kt::strihash(class_view));
            field.ObjectClassName.assign(class_view);
            type_display = std::format("obj<{}>", class_view);
            auto close = this->ctx.consume(TokenKind::Greater, ParserErrorCode::ExpectedToken);
            if (not close.ok()) return ParserResult<StmtNodePtr>::failure(close.error_ref());
         }
      }
      else if (type_name IS "ptr" or type_name IS "struct") {
         bool is_pointer = type_name IS "ptr";
         field.Type = is_pointer ? FD_POINTER : FD_STRUCT;
         field.NativeType = is_pointer ? NativeStructType::Pointer : NativeStructType::Struct;
         if (this->ctx.match(TokenKind::Less).ok()) {
            auto reference = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
            if (not reference.ok()) return ParserResult<StmtNodePtr>::failure(reference.error_ref());
            GCstr *reference_symbol = reference.value_ref().identifier();
            std::string_view reference_name(strdata(reference_symbol), reference_symbol->len);
            auto referenced = find_struct(&this->ctx.lua(), reference_name);
            if (referenced) {
               field.StructRef = struct_key(reference_name);
               field.StructDefinition = referenced;
               field.Type |= FD_STRUCT;
            }
            else if (is_pointer) {
               if (reference_name IS "bool" or reference_name IS "char" or reference_name IS "byte" or
                     reference_name IS "int8" or reference_name IS "uint8") field.Type |= FD_BYTE;
               else if (reference_name IS "int16" or reference_name IS "uint16") field.Type |= FD_WORD;
               else if (reference_name IS "int" or reference_name IS "uint") field.Type |= FD_INT;
               else if (reference_name IS "int64" or reference_name IS "uint64") field.Type |= FD_INT64;
               else if (reference_name IS "float") field.Type |= FD_FLOAT;
               else if (reference_name IS "double") field.Type |= FD_DOUBLE;
               else {
                  return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, reference.value_ref(),
                     std::format("Unknown struct or scalar name '{}'", reference_name));
               }
               if (reference_name.starts_with("uint") or reference_name IS "byte") field.Type |= FD_UNSIGNED;
            }
            else {
               return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, reference.value_ref(),
                  std::format("Unknown struct name '{}'; declarations must precede use", reference_name));
            }

            type_display = std::format("{}<{}", type_name, reference_name);

            // Handling for ptr<Struct[]>

            if (is_pointer and this->ctx.match(TokenKind::LeftBracket).ok()) {
               auto empty = this->ctx.consume(TokenKind::RightBracket, ParserErrorCode::ExpectedToken);
               if (not empty.ok()) return ParserResult<StmtNodePtr>::failure(empty.error_ref());
               field.Type |= FD_ARRAY;
               field.ArraySize = -1;
               type_display += "[]";
            }
            auto close = this->ctx.consume(TokenKind::Greater, ParserErrorCode::ExpectedToken);
            if (not close.ok()) return ParserResult<StmtNodePtr>::failure(close.error_ref());
            type_display += ">";
         }
         else if (not is_pointer) {
            return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, type_token,
               "struct fields require a referenced name, for example struct<User>");
         }
      }
      else {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnknownTypeName, type_token,
            std::format("Unknown struct field type '{}'", type_name));
      }

      if (type_display.empty()) type_display.assign(type_name);

      if (this->ctx.match(TokenKind::LeftBracket).ok()) {
         Token dimension = this->ctx.tokens().current();
         if (dynamic_array) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, dimension,
               "Dynamically sized array fields cannot have a fixed dimension");
         }
         lua_Number dimension_value = dimension.payload().as_number();

         if (dimension.kind() != TokenKind::Number or dimension_value < 1 or
               dimension_value > lua_Number(std::numeric_limits<int>::max()) or
               dimension_value != lua_Number(int64_t(dimension_value))) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, dimension,
               "Struct array dimensions must be positive integers within the supported range");
         }

         if ((field.Type & FD_STRING) and (field.Type & FD_CPP)) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, dimension,
               "Fixed arrays of owned strings are not supported");
         }

         field.Type |= FD_ARRAY;
         field.ArraySize = int(dimension_value);
         type_display += std::format("[{}]", int(dimension_value));
         this->ctx.tokens().advance();
         auto close = this->ctx.consume(TokenKind::RightBracket, ParserErrorCode::ExpectedToken);
         if (not close.ok()) return ParserResult<StmtNodePtr>::failure(close.error_ref());
      }

      field.precomputeNameHash();
      record.Fields.push_back(std::move(field));

      auto documentation = this->ctx.lex().documentation_for_line(
         field_token.value_ref().span().line.lineNumber());

      if (collect_meta) {
         meta.fields.push_back({ field_name, std::move(type_display), documentation,
            field_token.value_ref().span() });
      }

      if (not documentation.empty()) {
         this->ctx.lex().struct_field_documentation.push_back({ struct_name, field_name,
            std::move(documentation), field_token.value_ref().span() });
      }

      Token last = this->ctx.tokens().current();
      if (this->ctx.match(TokenKind::Comma).ok()) continue;
      if (this->ctx.check(TokenKind::EndToken)) continue;
      if (last.span().line.lineNumber() <= type_token.span().line.lineNumber()) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, last,
            "Expected a newline, ',' or 'end' after struct field");
      }
   }

   auto close = this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);
   if (not close.ok()) return ParserResult<StmtNodePtr>::failure(close.error_ref());
   if (record.Fields.empty()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, struct_token,
         "Struct declarations must contain at least one field");
   }

   bool inserted = false;
   const struct_record *existing = nullptr;
   std::string registration_detail;
   ERR registration = register_declared_struct(&this->ctx.lua(), std::move(record), &inserted, &existing,
      &registration_detail);
   if (registration != ERR::Okay) {
      if (registration != ERR::Exists) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token.value_ref(),
            registration_detail.empty() ? std::format("Failed to lay out struct '{}': {}", struct_name,
               GetErrorMsg(registration)) : registration_detail);
      }

      std::string location = (existing and not existing->DeclarationSource.empty()) ?
         std::format(" at {}:{}", existing->DeclarationSource, existing->DeclarationLine) : " from native code";
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token.value_ref(),
         std::format("Struct '{}' conflicts with its previous declaration{}", struct_name, location));
   }

   if (inserted) this->track_registered_struct(struct_key(struct_name));

   if (collect_meta) {
      meta.end_span = close.value_ref().span();
      this->ctx.lex().struct_declaration_metadata.push_back(std::move(meta));
   }

   // Declarations only register the layout.  Construction is explicit via struct<Name> { ... }, so no
   // constructor variable is bound and the declaration itself emits no bytecode.
   auto stmt = std::make_unique<StmtNode>(AstNodeKind::DoStmt, struct_token.span());
   stmt->data = DoStmtPayload(make_block(struct_token.span(), {}));
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

static bool is_prefixed_attribute_token(TokenStreamAdapter &Tokens)
{
   Token current = Tokens.current();
   if (current.raw() IS '<') return true;

   if (current.kind() != TokenKind::Identifier) return false;
   GCstr *symbol = current.identifier();
   if (not symbol) return false;

   std::string_view name(strdata(symbol), symbol->len);
   if (name != "const" and name != "close" and name != "view" and name != "weak") return false;
   return Tokens.peek(1).raw() IS '<';
}

ParserResult<int64_t> AstBuilder::parse_enum_integer_literal()
{
   int sign = 1;
   Token token = this->ctx.tokens().current();
   if (token.kind() IS TokenKind::Plus or token.kind() IS TokenKind::Minus) {
      if (token.kind() IS TokenKind::Minus) sign = -1;
      this->ctx.tokens().advance();
      token = this->ctx.tokens().current();
   }

   if (not token.is(TokenKind::Number)) {
      return this->fail<int64_t>(ParserErrorCode::UnexpectedToken, token,
         "Enum values must be integer literals");
   }

   double number_value = token.payload().as_number();
   if (not std::isfinite(number_value) or std::trunc(number_value) != number_value) {
      return this->fail<int64_t>(ParserErrorCode::UnexpectedToken, token,
         "Enum values must be integer literals");
   }

   double signed_value = number_value * double(sign);
   constexpr double min_value = double(std::numeric_limits<int64_t>::min());
   constexpr double max_value = double(std::numeric_limits<int64_t>::max());
   if (signed_value < min_value or signed_value > max_value) {
      return this->fail<int64_t>(ParserErrorCode::UnexpectedToken, token,
         "Enum integer literal is out of range");
   }

   this->ctx.tokens().advance();
   return ParserResult<int64_t>::success(int64_t(signed_value));
}

ParserResult<StmtNodePtr> AstBuilder::parse_enum(const Token &StartToken)
{
   if (not this->at_top_level()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Enum declarations are only allowed at top-level scope");
   }

   Token enum_token = this->ctx.tokens().current();
   auto enum_result = this->ctx.consume(TokenKind::Enum, ParserErrorCode::ExpectedToken);
   if (not enum_result.ok()) return ParserResult<StmtNodePtr>::failure(enum_result.error_ref());

   auto prefix_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
   if (not prefix_token.ok()) return ParserResult<StmtNodePtr>::failure(prefix_token.error_ref());

   GCstr *prefix_symbol = prefix_token.value_ref().identifier();
   if (not is_uppercase_enum_name(prefix_symbol)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, prefix_token.value_ref(),
         "Declare enum prefixes in uppercase only");
   }

   if (this->ctx.check(TokenKind::Colon)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Enum prefixes cannot use a type annotation");
   }

   if (is_prefixed_attribute_token(this->ctx.tokens())) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Enum prefixes cannot use declaration attributes");
   }

   auto open_brace = this->ctx.consume(TokenKind::LeftBrace, ParserErrorCode::ExpectedToken);
   if (not open_brace.ok()) return ParserResult<StmtNodePtr>::failure(open_brace.error_ref());

   std::vector<EnumConstantDecl> constants;
   std::vector<std::string> members;
   int64_t next_value = 0;
   std::string prefix(strdata(prefix_symbol), prefix_symbol->len);

   while (not this->ctx.check(TokenKind::RightBrace)) {
      if (this->ctx.check(TokenKind::EndOfFile)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedEndOfFile, enum_token,
            "Unterminated enum declaration");
      }

      auto member_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not member_token.ok()) return ParserResult<StmtNodePtr>::failure(member_token.error_ref());

      GCstr *member_symbol = member_token.value_ref().identifier();
      if (not is_uppercase_enum_name(member_symbol)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, member_token.value_ref(),
            "Declare enum members in uppercase only");
      }

      std::string member(strdata(member_symbol), member_symbol->len);
      for (const std::string &existing : members) {
         if (existing IS member) {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, member_token.value_ref(),
               "Duplicate enum member '" + member + "'");
         }
      }
      members.push_back(member);

      int64_t value = next_value;
      if (this->ctx.match(TokenKind::Equals).ok()) {
         auto explicit_value = this->parse_enum_integer_literal();
         if (not explicit_value.ok()) return ParserResult<StmtNodePtr>::failure(explicit_value.error_ref());
         value = explicit_value.value_ref();
      }

      constants.push_back(EnumConstantDecl{ prefix + "_" + member, value, member_token.value_ref().span() });
      if (value IS std::numeric_limits<int64_t>::max()) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, member_token.value_ref(),
            "Enum value overflow");
      }
      next_value = value + 1;

      if (this->ctx.match(TokenKind::Comma).ok()) {
         continue;
      }
      if (not this->ctx.check(TokenKind::RightBrace)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, this->ctx.tokens().current(),
            "Expected ',' or '}' in enum declaration");
      }
   }

   auto close_brace = this->ctx.consume(TokenKind::RightBrace, ParserErrorCode::ExpectedToken);
   if (not close_brace.ok()) return ParserResult<StmtNodePtr>::failure(close_brace.error_ref());

   if (constants.empty()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, StartToken,
         "Enum declarations must contain at least one member");
   }

   std::string duplicate_name;
   SourceSpan duplicate_span{};

   {
      std::unique_lock lock(glConstantMutex);
      for (const EnumConstantDecl &constant : constants) {
         uint32_t hash = kt::strhash(constant.name);
         if (glConstantRegistry.contains(hash)) {
            duplicate_name = constant.name;
            duplicate_span = constant.span;
            break;
         }
      }

      if (duplicate_name.empty()) {
         for (const EnumConstantDecl &constant : constants) {
            uint32_t hash = kt::strhash(constant.name);
            glConstantRegistry.emplace(hash, TiriConstant(constant.value));
            this->track_registered_enum_constant(hash);
         }
      }
   }

   if (not duplicate_name.empty()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
         Token::from_span(duplicate_span, TokenKind::Identifier),
         "Duplicate enum constant '" + duplicate_name + "'");
   }

   tiri::import_cache::EnumDescriptor descriptor;
   descriptor.Name = prefix;
   for (size_t i = 0; i < members.size(); ++i) {
      tiri::import_cache::ConstantValue value;
      value.Kind = tiri::import_cache::ConstantKind::INTEGER;
      value.Integer = constants[i].value;
      descriptor.Members.push_back({ members[i], std::move(value) });
   }
   GCstr *source_symbol = this->current_source_file();
   std::string source(strdata(source_symbol), source_symbol->len);
   this->root_builder()->ctx.lex().imported_enum_declarations.push_back({
      std::move(source), std::move(descriptor)
   });

   return ParserResult<StmtNodePtr>::success(nullptr);
}

//********************************************************************************************************************
// Parses function declarations, including context bindings, dot-qualified paths and thunk functions.

ParserResult<StmtNodePtr> AstBuilder::parse_function_stmt()
{
   Token func_token = this->ctx.tokens().current();
   bool is_thunk = (func_token.kind() IS TokenKind::ThunkToken);
   this->ctx.tokens().advance();

   auto binding = this->parse_function_binding(is_thunk);
   if (not binding.ok()) return ParserResult<StmtNodePtr>::failure(binding.error_ref());

   FunctionNamePath path;
   auto name_token = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
   if (not name_token.ok()) return ParserResult<StmtNodePtr>::failure(name_token.error_ref());
   if (this->is_module_namespace_name(name_token.value_ref().identifier())) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token.value_ref(),
         "Module namespaces cannot be declared as functions or have members replaced");
   }
   path.segments.push_back(make_identifier(name_token.value_ref()));

   while (this->ctx.match(TokenKind::Dot).ok()) {
      auto seg = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not seg.ok()) return ParserResult<StmtNodePtr>::failure(seg.error_ref());
      path.segments.push_back(make_identifier(seg.value_ref()));
   }

   GCstr *funcname = nullptr;
   if (not path.segments.empty()) funcname = path.segments.back().symbol;

   auto fn = this->parse_function_literal(func_token, is_thunk, funcname, std::move(binding.value_ref()));
   if (not fn.ok()) return ParserResult<StmtNodePtr>::failure(fn.error_ref());
   ExprNodePtr function_expr = std::move(fn.value_ref());

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::FunctionStmt, this->span_from(func_token, name_token.value_ref()));
   FunctionStmtPayload payload(std::move(path), move_function_payload(function_expr));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses if-then-else conditional statements with support for elseif chains.

ParserResult<StmtNodePtr> AstBuilder::parse_if()
{
   Token if_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();
   std::vector<IfClause> clauses;
   auto condition = this->parse_expression();
   if (not condition.ok()) return ParserResult<StmtNodePtr>::failure(condition.error_ref());

   this->ctx.consume(TokenKind::ThenToken, ParserErrorCode::ExpectedToken);
   auto then_block = this->parse_scoped_block({ TokenKind::ElseIf, TokenKind::Else, TokenKind::EndToken });
   if (not then_block.ok()) return ParserResult<StmtNodePtr>::failure(then_block.error_ref());

   IfClause clause;
   clause.condition = std::move(condition.value_ref());
   clause.block = std::move(then_block.value_ref());
   clauses.push_back(std::move(clause));

   while (this->ctx.check(TokenKind::ElseIf)) {
      this->ctx.tokens().advance();
      auto cond = this->parse_expression();
      if (not cond.ok()) return ParserResult<StmtNodePtr>::failure(cond.error_ref());
      this->ctx.consume(TokenKind::ThenToken, ParserErrorCode::ExpectedToken);
      auto block = this->parse_scoped_block({ TokenKind::ElseIf, TokenKind::Else, TokenKind::EndToken });
      if (not block.ok()) return ParserResult<StmtNodePtr>::failure(block.error_ref());
      IfClause elseif_clause;
      elseif_clause.condition = std::move(cond.value_ref());
      elseif_clause.block = std::move(block.value_ref());
      clauses.push_back(std::move(elseif_clause));
   }

   if (this->ctx.match(TokenKind::Else).ok()) {
      auto else_block = this->parse_scoped_block({ TokenKind::EndToken });
      if (not else_block.ok()) {
         return ParserResult<StmtNodePtr>::failure(else_block.error_ref());
      }
      IfClause else_clause;
      else_clause.condition = nullptr;
      else_clause.block = std::move(else_block.value_ref());
      clauses.push_back(std::move(else_clause));
   }

   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::IfStmt, if_token.span());
   IfStmtPayload payload(std::move(clauses));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses while-do loop statements.

ParserResult<StmtNodePtr> AstBuilder::parse_while()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();
   auto condition = this->parse_expression();
   if (not condition.ok()) return ParserResult<StmtNodePtr>::failure(condition.error_ref());
   this->ctx.consume(TokenKind::DoToken, ParserErrorCode::ExpectedToken);
   auto body = this->parse_scoped_block({ TokenKind::EndToken });
   if (not body.ok()) return ParserResult<StmtNodePtr>::failure(body.error_ref());
   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::WhileStmt, token.span());
   LoopStmtPayload payload(LoopStyle::WhileLoop, std::move(condition.value_ref()), std::move(body.value_ref()));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses repeat-until loop statements.

ParserResult<StmtNodePtr> AstBuilder::parse_repeat()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();
   const TokenKind terms[] = { TokenKind::Until };
   BlockDepthScope block_scope(*this);
   auto body = this->parse_block(terms);
   if (not body.ok()) return ParserResult<StmtNodePtr>::failure(body.error_ref());
   this->ctx.consume(TokenKind::Until, ParserErrorCode::ExpectedToken);
   auto condition = this->parse_expression();
   if (not condition.ok()) return ParserResult<StmtNodePtr>::failure(condition.error_ref());

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::RepeatStmt, token.span());
   LoopStmtPayload payload(LoopStyle::RepeatUntil, std::move(condition.value_ref()), std::move(body.value_ref()));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses do-end block statements that create a new scope.

ParserResult<StmtNodePtr> AstBuilder::parse_do()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();
   const TokenKind terms[] = { TokenKind::EndToken };
   BlockDepthScope block_scope(*this);
   auto block = this->parse_block(terms);
   if (not block.ok()) return ParserResult<StmtNodePtr>::failure(block.error_ref());

   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::DoStmt, token.span());
   DoStmtPayload payload(std::move(block.value_ref()));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses a temporary table-context block.  The reference grammar deliberately excludes calls and safe access so the
// receiver is a stable identifier/member/index path evaluated exactly once at entry.

ParserResult<StmtNodePtr> AstBuilder::parse_using()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();

   auto reference = this->parse_primary();
   if (not reference.ok()) return ParserResult<StmtNodePtr>::failure(reference.error_ref());

   auto is_reference = [](const ExprNode *Node, const auto &Self) -> bool {
      if (not Node) return false;
      if (Node->kind IS AstNodeKind::IdentifierExpr) return true;
      if (Node->kind IS AstNodeKind::MemberExpr) {
         const auto &payload = std::get<MemberExprPayload>(Node->data);
         return Self(payload.table.get(), Self);
      }
      if (Node->kind IS AstNodeKind::IndexExpr) {
         const auto &payload = std::get<IndexExprPayload>(Node->data);
         return Self(payload.table.get(), Self);
      }
      return false;
   };

   if (not is_reference(reference.value_ref().get(), is_reference)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, token,
         "using block requires an identifier, member or index reference");
   }

   this->ctx.consume(TokenKind::DoToken, ParserErrorCode::ExpectedToken);
   auto block = this->parse_scoped_block({ TokenKind::EndToken });
   if (not block.ok()) return ParserResult<StmtNodePtr>::failure(block.error_ref());
   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::ContextStmt, token.span());
   stmt->data = ContextStmtPayload(std::move(reference.value_ref()), std::move(block.value_ref()));
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses with statements: with expr1, expr2 do ... end
// Auto-locks Kotuku objects for the duration of the block, unlocking when scope exits.

ParserResult<StmtNodePtr> AstBuilder::parse_with()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume 'with'

   auto exprs = this->parse_expression_list();
   if (not exprs.ok()) return ParserResult<StmtNodePtr>::failure(exprs.error_ref());

   this->ctx.consume(TokenKind::DoToken, ParserErrorCode::ExpectedToken);

   const TokenKind terms[] = { TokenKind::EndToken };
   BlockDepthScope block_scope(*this);
   auto body = this->parse_block(terms);
   if (not body.ok()) return ParserResult<StmtNodePtr>::failure(body.error_ref());

   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::WithStmt, token.span());
   WithStmtPayload payload(std::move(exprs.value_ref()), std::move(body.value_ref()));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses defer statements that execute code when the current scope exits.

ParserResult<StmtNodePtr> AstBuilder::parse_defer()
{
   Token token = this->ctx.tokens().current();
   this->ctx.tokens().advance();
   bool has_params = this->ctx.check(TokenKind::LeftParen);
   ParameterListResult param_info;

   if (has_params) {
      auto parsed = this->parse_parameter_list(true);
      if (not parsed.ok()) return ParserResult<StmtNodePtr>::failure(parsed.error_ref());
      param_info = std::move(parsed.value_ref());
   }

   const TokenKind body_terms[] = { TokenKind::EndToken };
   BlockDepthScope block_scope(*this);
   int saved_handler_depth = this->handler_depth;
   this->handler_depth = 0;
   auto body = this->parse_block(body_terms);
   this->handler_depth = saved_handler_depth;
   if (not body.ok()) return ParserResult<StmtNodePtr>::failure(body.error_ref());
   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   ExprNodeList args;
   if (this->ctx.match(TokenKind::LeftParen).ok()) {
      if (not this->ctx.check(TokenKind::RightParen)) {
         auto parsed_args = this->parse_expression_list();
         if (not parsed_args.ok()) return ParserResult<StmtNodePtr>::failure(parsed_args.error_ref());
         args = std::move(parsed_args.value_ref());
      }
      this->ctx.consume(TokenKind::RightParen, ParserErrorCode::ExpectedToken);
   }

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::DeferStmt, token.span());
   DeferStmtPayload payload(make_function_payload(std::move(param_info.parameters), param_info.is_vararg,
      std::move(body.value_ref())), std::move(args));
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parse return payload shared by explicit returns and conditional shorthand returns.

ParserResult<ReturnStmtPayload> AstBuilder::parse_return_payload(const Token& return_token, bool same_line_only)
{
   ExprNodeList values;
   bool forwards_call = false;
   Token current = this->ctx.tokens().current();

   bool is_terminator = this->ctx.check(TokenKind::EndToken) or this->ctx.check(TokenKind::Else) or
      this->ctx.check(TokenKind::ElseIf) or this->ctx.check(TokenKind::Until) or
      this->ctx.check(TokenKind::EndOfFile) or this->ctx.check(TokenKind::Semicolon);

   bool same_line = same_line_only
      ? ((current.kind() IS TokenKind::EndOfFile) ? false : (current.span().line IS return_token.span().line))
      : true;

   bool parse_values = not is_terminator and (not same_line_only or same_line);

   if (parse_values) {
      auto exprs = this->parse_expression_list();
      if (not exprs.ok()) return ParserResult<ReturnStmtPayload>::failure(exprs.error_ref());
      if (not exprs.value_ref().empty() and
          (exprs.value_ref().back()->kind IS AstNodeKind::CallExpr or
           exprs.value_ref().back()->kind IS AstNodeKind::SafeCallExpr)) {
         forwards_call = true;
      }
      values = std::move(exprs.value_ref());
   }

   if (this->ctx.match(TokenKind::Semicolon).ok()) {
      // Optional separator consumed.
   }

   ReturnStmtPayload payload(std::move(values), forwards_call);
   return ParserResult<ReturnStmtPayload>::success(std::move(payload));
}

//********************************************************************************************************************
// Parses return statements with optional return values.

ParserResult<StmtNodePtr> AstBuilder::parse_return()
{
   Token token = this->ctx.tokens().current();

   // Local imports remain inline, so their top-level returns still affect the importing script.  Non-local modules
   // execute in an initialiser frame and use ordinary function-local return semantics.
   if (this->ctx.is_being_imported() and this->at_top_level() and not this->module_initialiser) {
      this->ctx.emit_warning(ParserErrorCode::UnexpectedToken, token,
         "Top-level 'return' in imported file will return from the importing script's scope");
   }

   this->ctx.tokens().advance();
   auto payload = this->parse_return_payload(token, false);
   if (not payload.ok()) return ParserResult<StmtNodePtr>::failure(payload.error_ref());

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::ReturnStmt, token.span());
   stmt->data = std::move(payload.value_ref());
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses try...except...end exception handling blocks.
//
// Syntax:
//   try
//      <body>
//   except [e] [when { ERR_A, ERR_B } | when ERR_C]
//      <handler>
//   [except ...]
//   end

ParserResult<StmtNodePtr> AstBuilder::parse_try()
{
   Token try_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume 'try'

   // Parse optional <trace> attribute
   bool enable_trace = false;
   if (this->ctx.tokens().current().raw() IS '<') {
      this->ctx.tokens().advance();  // consume '<'
      auto attribute = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not attribute.ok()) return ParserResult<StmtNodePtr>::failure(attribute.error_ref());

      if (GCstr *attr_name = attribute.value_ref().identifier()) {
         std::string_view view(strdata(attr_name), attr_name->len);
         if (view IS std::string_view("trace")) {
            enable_trace = true;
         }
         else {
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken,
               attribute.value_ref(), "Unknown try attribute, expected 'trace'");
         }
      }

      if (not this->ctx.lex_opt('>')) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken,
            this->ctx.tokens().current(), "Expected '>' after try attribute");
      }
   }

   // Parse try block body - terminates on 'except', 'success', or 'end'
   const TokenKind try_terms[] = { TokenKind::ExceptToken, TokenKind::SuccessToken, TokenKind::EndToken };
   std::unique_ptr<BlockStmt> try_block;
   {
      BlockDepthScope block_scope(*this);
      auto try_body = this->parse_block(try_terms);
      if (not try_body.ok()) return ParserResult<StmtNodePtr>::failure(try_body.error_ref());
      try_block = std::move(try_body.value_ref());
   }

   std::vector<ExceptClause> clauses;
   bool has_catch_all = false;

   // Parse except clauses
   while (this->ctx.check(TokenKind::ExceptToken)) {
      if (has_catch_all) {
         // Error: catch-all must be last
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
            "Catch-all 'except' must be the last clause");
      }

      Token except_token = this->ctx.tokens().current();
      this->ctx.tokens().advance();  // consume 'except'

      ExceptClause clause;
      clause.span = this->ctx.tokens().current().span();

      // Check for optional exception variable
      // Patterns: `except e when ...`, `except e`, `except when ...`, `except`
      // The exception variable must be on the same line as 'except'
      if (this->ctx.check(TokenKind::Identifier)) {
         Token name_token = this->ctx.tokens().current();
         // Only treat as exception variable if on same line as 'except'
         if (name_token.span().line IS except_token.span().line) {
            this->ctx.tokens().advance();
            clause.exception_var = make_identifier(name_token);
         }
      }

      // Optional when clause for filtering
      // Check for unexpected tokens on the same line after 'except [var]' (e.g., 'where' instead of 'when')
      if (this->ctx.check(TokenKind::Identifier)) {
         Token unexpected = this->ctx.tokens().current();
         if (unexpected.span().line IS except_token.span().line) {
            GCstr *ident = unexpected.identifier();
            return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, unexpected,
               "Expected 'when' or newline after 'except', not '" + std::string(strdata(ident), ident->len) + "'");
         }
      }

      if (this->ctx.check(TokenKind::When)) {
         this->ctx.tokens().advance();  // consume 'when'

         // Parse error code filter(s): when ERR_A or when ERR_A, ERR_B
         auto first_code = this->parse_expression();
         if (not first_code.ok()) return ParserResult<StmtNodePtr>::failure(first_code.error_ref());
         clause.filter_codes.push_back(std::move(first_code.value_ref()));

         // Continue parsing comma-separated codes.
         while (this->ctx.check(TokenKind::Comma)) {
            this->ctx.tokens().advance();  // consume ','

            Token code_token = this->ctx.tokens().current();
            if (clause.filter_codes.size() >= MAX_EXCEPTION_FILTER_CODES) {
               return this->fail<StmtNodePtr>(ParserErrorCode::TooManyExceptionFilters, code_token,
                  "An 'except ... when' clause supports at most 4 error codes");
            }

            auto next_code = this->parse_expression();
            if (not next_code.ok()) return ParserResult<StmtNodePtr>::failure(next_code.error_ref());
            clause.filter_codes.push_back(std::move(next_code.value_ref()));
         }
      }
      else {
         has_catch_all = true;  // No 'when' = catch-all
      }

      // Parse except block body - terminates on next 'except', 'success', or 'end'
      const TokenKind except_terms[] = { TokenKind::ExceptToken, TokenKind::SuccessToken, TokenKind::EndToken };
      {
         BlockDepthScope block_scope(*this);
         ++this->handler_depth;
         auto except_body = this->parse_block(except_terms);
         --this->handler_depth;
         if (not except_body.ok()) return ParserResult<StmtNodePtr>::failure(except_body.error_ref());
         clause.block = std::move(except_body.value_ref());
      }

      clauses.push_back(std::move(clause));
   }

   // Parse optional success clause
   std::unique_ptr<BlockStmt> success_block;
   if (this->ctx.check(TokenKind::SuccessToken)) {
      this->ctx.tokens().advance();  // consume 'success'

      // Parse success block body - terminates on 'end'
      const TokenKind success_terms[] = { TokenKind::EndToken };
      {
         BlockDepthScope block_scope(*this);
         auto success_body = this->parse_block(success_terms);
         if (not success_body.ok()) return ParserResult<StmtNodePtr>::failure(success_body.error_ref());
         success_block = std::move(success_body.value_ref());
      }
   }

   this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);

   // Build the statement
   auto stmt = std::make_unique<StmtNode>(AstNodeKind::TryExceptStmt, try_token.span());
   TryExceptPayload payload;
   payload.try_block = std::move(try_block);
   payload.except_clauses = std::move(clauses);
   payload.success_block = std::move(success_block);
   payload.enable_trace = enable_trace;
   stmt->data = std::move(payload);

   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses checkall...end automatic native error promotion blocks.

ParserResult<StmtNodePtr> AstBuilder::parse_checkall()
{
   Token checkall_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();

   const TokenKind terms[] = { TokenKind::EndToken, TokenKind::ExceptToken, TokenKind::SuccessToken };
   std::unique_ptr<BlockStmt> block;
   {
      BlockDepthScope block_scope(*this);
      auto body = this->parse_block(terms);
      if (not body.ok()) return ParserResult<StmtNodePtr>::failure(body.error_ref());
      block = std::move(body.value_ref());
   }

   if (this->ctx.check(TokenKind::ExceptToken) or this->ctx.check(TokenKind::SuccessToken)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "A checkall block does not support 'except' or 'success' clauses");
   }

   auto end_result = this->ctx.consume(TokenKind::EndToken, ParserErrorCode::ExpectedToken);
   if (not end_result.ok()) return ParserResult<StmtNodePtr>::failure(end_result.error_ref());

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::CheckallStmt, checkall_token.span());
   stmt->data.emplace<CheckallStmtPayload>(std::move(block));
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses raise statements: raise expression [, message]
//
// The first expression is normally the error code.  If it evaluates to a string and no comma message is supplied, the
// emitter treats it as the custom message and lets the runtime default the error code to ERR::Exception.

ParserResult<StmtNodePtr> AstBuilder::parse_raise()
{
   Token raise_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume 'raise'

   Token next = this->ctx.tokens().current();
   bool omitted = next.span().line != raise_token.span().line or
      next.kind() IS TokenKind::EndToken or next.kind() IS TokenKind::ExceptToken or
      next.kind() IS TokenKind::SuccessToken or next.kind() IS TokenKind::Else or
      next.kind() IS TokenKind::ElseIf or next.kind() IS TokenKind::Until or
      next.kind() IS TokenKind::EndOfFile or next.kind() IS TokenKind::Semicolon;
   RaisePayload payload;
   if (omitted) {
      if (not this->handler_depth) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, raise_token,
            "bare raise is only valid inside an except handler");
      }
      payload.rethrow = true;
   }
   else {
      bool parenthesised = this->ctx.check(TokenKind::LeftParen);
      if (parenthesised) {
         // A grouped first operand may continue with an operator or suffix in the original statement syntax.
         size_t offset = 1;
         int depth = 1;
         while (depth > 0) {
            Token ahead = this->ctx.tokens().peek(offset++);
            if (ahead.kind() IS TokenKind::EndOfFile) break;
            if (ahead.kind() IS TokenKind::LeftParen) ++depth;
            else if (ahead.kind() IS TokenKind::RightParen) --depth;
         }
         if (depth IS 0) {
            Token after = this->ctx.tokens().peek(offset);
            if (this->match_binary_operator(after) or after.kind() IS TokenKind::Dot or
                after.kind() IS TokenKind::LeftBracket or after.kind() IS TokenKind::LeftParen) parenthesised = false;
         }
      }
      auto parsed = this->parse_raise_payload(parenthesised);
      if (not parsed.ok()) return ParserResult<StmtNodePtr>::failure(parsed.error_ref());
      payload = std::move(parsed.value_ref());
      if (this->ctx.check(TokenKind::Comma) and not payload.message) {
         this->ctx.tokens().advance();
         auto message = this->parse_expression();
         if (not message.ok()) return ParserResult<StmtNodePtr>::failure(message.error_ref());
         payload.message = std::move(message.value_ref());
      }
   }
   auto stmt = std::make_unique<StmtNode>(AstNodeKind::RaiseStmt, raise_token.span());
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

ParserResult<RaisePayload> AstBuilder::parse_raise_payload(bool Parenthesised)
{
   if (Parenthesised) this->ctx.tokens().advance();
   if (this->ctx.check(TokenKind::RightParen) or this->ctx.check(TokenKind::Comma)) {
      return this->fail<RaisePayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "raise requires one value or a code and message");
   }
   RaisePayload payload;
   auto value = this->parse_expression();
   if (not value.ok()) return ParserResult<RaisePayload>::failure(value.error_ref());
   payload.error_code = std::move(value.value_ref());
   if (this->ctx.check(TokenKind::Comma)) {
      this->ctx.tokens().advance();
      if (this->ctx.check(TokenKind::RightParen) or this->ctx.check(TokenKind::Comma)) {
         return this->fail<RaisePayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
            "raise requires a message after the comma");
      }
      auto message = this->parse_expression();
      if (not message.ok()) return ParserResult<RaisePayload>::failure(message.error_ref());
      payload.message = std::move(message.value_ref());
   }
   if (this->ctx.check(TokenKind::Comma)) {
      return this->fail<RaisePayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "raise accepts at most two arguments");
   }
   if (Parenthesised) {
      auto close = this->ctx.consume(TokenKind::RightParen, ParserErrorCode::ExpectedToken);
      if (not close.ok()) return ParserResult<RaisePayload>::failure(close.error_ref());
   }
   return ParserResult<RaisePayload>::success(std::move(payload));
}

//********************************************************************************************************************
// Parses check statements: check expression
//
// The check keyword raises an exception only if the error code >= ERR::ExceptionThreshold.

ParserResult<StmtNodePtr> AstBuilder::parse_check()
{
   Token check_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume 'check'

   // Parse error code expression (required)
   auto error_code = this->parse_expression();
   if (not error_code.ok()) return ParserResult<StmtNodePtr>::failure(error_code.error_ref());

   CheckStmtPayload payload;
   payload.error_code = std::move(error_code.value_ref());

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::CheckStmt, check_token.span());
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Compilation-local cache observation helpers.

tiri::cache::Manifest *AstBuilder::cache_manifest()
{
   return this->root_builder()->ctx.lua().cache_manifest_capture;
}

std::string AstBuilder::cache_context_path()
{
   AstBuilder *root = this->root_builder();
   auto &lex = root->ctx.lex();
   const uint8_t descriptor = this->ctx.lex().current_source_descriptor;
   if (descriptor < lex.compilation_sources.size()) return lex.compilation_sources[descriptor].canonical_path;

   std::string result = this->ctx.lex().chunk_arg ? this->ctx.lex().chunk_arg : "";
   if (not result.empty() and (result[0] IS '@' or result[0] IS '=')) result.erase(0, 1);
   return result;
}

void AstBuilder::record_conditional_input(
   tiri::cache::ConditionalKind Kind, std::string_view Name, std::string_view Value)
{
   if (auto manifest = this->cache_manifest()) {
      manifest->ConditionalInputs.push_back({ Kind, std::string(Name), this->cache_context_path(),
         std::string(Value) });
   }
}

void AstBuilder::record_module_observation(std::string_view Name, bool Available)
{
   this->record_conditional_input(tiri::cache::ConditionalKind::MODULE_AVAILABLE, Name,
      Available ? "true" : "false");
}

//********************************************************************************************************************
// Validates an include module name before load_module_defs() touches the module loader.

static bool include_module_name_is_valid(std::string_view Module)
{
   if (Module.empty() or Module.size() >= 32) return false;

   for (char c : Module) {
      if ((c >= 'a') and (c <= 'z')) continue;
      if ((c >= 'A') and (c <= 'Z')) continue;
      if ((c >= '0') and (c <= '9')) continue;
      return false;
   }

   return true;
}

//********************************************************************************************************************
// Parses a contextual module namespace declaration: module <name> as <namespace>.
//
// Source references are recognised from module_namespaces and may only form named member expressions.  The namespace
// itself never becomes a Tiri value or a global-table entry; BC_MODACT populates only the hidden callable locals that
// are actually referenced by the compilation unit.

ParserResult<StmtNodePtr> AstBuilder::parse_module_decl()
{
   Token module_token = this->ctx.tokens().current();
   if (not this->at_top_level()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, module_token,
         "Module declarations are only permitted at compilation-unit level");
   }
   this->ctx.tokens().advance();

   Token name_token = this->ctx.tokens().current();
   if (name_token.kind() != TokenKind::Identifier or not name_token.identifier()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, name_token,
         "Module name must be an identifier");
   }
   std::string module_name(strdata(name_token.identifier()), name_token.identifier()->len);
   if (not include_module_name_is_valid(module_name)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token,
         "Invalid module name; only alpha-numeric names shorter than 32 characters are permitted");
   }
   this->ctx.tokens().advance();

   Token as_token = this->ctx.tokens().current();
   if (as_token.kind() != TokenKind::AsToken) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, as_token,
         "Expected 'as' after module name");
   }
   this->ctx.tokens().advance();

   Token namespace_token = this->ctx.tokens().current();
   if (namespace_token.kind() != TokenKind::Identifier or not namespace_token.identifier()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, namespace_token,
         "Module namespace must be an identifier");
   }
   GCstr *namespace_name = namespace_token.identifier();
   this->ctx.tokens().advance();

   Token trailing = this->ctx.tokens().current();
   if (trailing.span().line IS namespace_token.span().line and trailing.kind() != TokenKind::Semicolon and
         trailing.kind() != TokenKind::EndOfFile and trailing.kind() != TokenKind::CompileEnd) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, trailing,
         "Unexpected token after module namespace declaration");
   }

   if (auto existing = this->find_module_namespace(namespace_name)) {
      if (kt::iequals(existing->canonical_module, module_name)) {
         return ParserResult<StmtNodePtr>::success(nullptr);
      }
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, namespace_token,
         std::format("Module namespace '{}' is already bound to module '{}'",
            std::string_view(strdata(namespace_name), namespace_name->len), existing->canonical_module));
   }

   // 'mSys' is the compiler-managed namespace for Core.  Redeclaring it against another module is rejected even when
   // the unit has not yet referenced it, so the diagnostic does not depend on statement order.

   if (this->is_module_namespace_name(namespace_name) and not kt::iequals(module_name, "core")) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, namespace_token,
         std::format("Module namespace '{}' is reserved for the core module",
            std::string_view(strdata(namespace_name), namespace_name->len)));
   }

   if (auto error = load_module_defs(module_name); error != ERR::Okay) {
      this->record_module_observation(module_name, false);
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token,
         std::format("Module '{}' is not available: {}. Guard optional dependencies with "
            "@if(exists='modules:{}').", module_name, GetErrorMsg(error), module_name));
   }
   this->record_module_observation(module_name, true);

   StaticModuleHandle signature = static_module_by_name(module_name);
   std::string canonical_module = signature ? std::string(static_module_name(signature)) : module_name;

   // Aliases of one canonical module share a single dependency record, so their referenced functions are pooled and
   // deduplicated into one activation.

   auto [dependency_index, dependency_created] = this->find_or_create_module_dependency(
      canonical_module, module_token.span(), false);
   ModuleDependency *dependency = this->module_dependencies[dependency_index].get();
   const bool needs_activation = dependency_created or dependency->compile_time_only;
   dependency->compile_time_only = false;

   ModuleNamespaceSymbol symbol;
   symbol.source_name = namespace_name;
   symbol.module = signature;
   symbol.canonical_module = canonical_module;
   symbol.dependency = dependency_index;
   this->module_namespaces.emplace(namespace_name, std::move(symbol));

   if (not needs_activation) return ParserResult<StmtNodePtr>::success(nullptr);

   #ifdef INCLUDE_TIPS
   std::string_view namespace_view(strdata(namespace_name), namespace_name->len);
   if (namespace_view.size() < 2 or namespace_view[0] != 'm' or
         namespace_view[1] < 'A' or namespace_view[1] > 'Z') {
      this->ctx.emit_tip(3, TipCategory::Style,
         std::format("Module namespace '{}' does not follow the recommended 'mName' convention", namespace_view),
         namespace_token);
   }
   #endif

   return ParserResult<StmtNodePtr>::success(
      this->make_dependency_activation(*dependency, module_token.span()));
}

//********************************************************************************************************************
// Parses include statements: include 'module', 'module2'
//
// Include is a compile-time statement.  It loads module constants and struct definitions while parsing and emits no
// runtime bytecode.

ParserResult<StmtNodePtr> AstBuilder::parse_include_stmt()
{
   Token include_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume 'include'

   bool first_item = true;

   while (true) {
      Token name_token = this->ctx.tokens().current();
      if (not name_token.is(TokenKind::String)) {
         const char *message = first_item ? "Include module name must be a string literal" :
            "'include' list items must be string literals";
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, name_token, message);
      }

      GCstr *name_str = name_token.payload().as_string();
      if (not name_str) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, name_token, "Invalid include module name");
      }

      std::string module_name(strdata(name_str), name_str->len);
      if (not include_module_name_is_valid(module_name)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token,
            "Invalid module name; only alpha-numeric names shorter than 32 characters are permitted with include");
      }

      if (auto error = load_module_defs(module_name); error != ERR::Okay) {
         this->record_module_observation(module_name, false);
         std::string message;
         if (error IS ERR::FileNotFound) message = std::format("Requested include file '{}' does not exist", module_name);
         else message = std::format("Failed to process include file '{}': {}", module_name, GetErrorMsg(error));

         return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token, std::move(message));
      }
      this->record_module_observation(module_name, true);

      // Preserve compile-time includes in imported-module interfaces.  They emit no activation bytecode, but a warm
      // cache hit must load the same definitions before its parent continues parsing.

      StaticModuleHandle signature = static_module_by_name(module_name);
      std::string canonical_module = signature ? std::string(static_module_name(signature)) : module_name;
      auto [dependency_index, dependency_created] =
         this->find_or_create_module_dependency(canonical_module, include_token.span(), true);
      if (dependency_created) this->module_dependencies[dependency_index]->compile_time_only = true;

      this->ctx.tokens().advance();  // consume module string
      first_item = false;

      if (not this->ctx.match(TokenKind::Comma).ok()) break;
   }

   (void)include_token;
   return ParserResult<StmtNodePtr>::success(nullptr);
}

//********************************************************************************************************************
// Parses one import list entry.
//
// The import statement is a compile-time feature that reads and parses the referenced file.  Local imports inline its
// statements; non-local imports retain the same AST for analysis and lower it into a module initialiser.
//
// When using 'as alias' syntax, the imported library must declare a namespace. The alias creates a local const variable
// that references _LIB['namespace'] for convenient access to the library exports.

static bool contextual_identifier(const Token &TokenValue, std::string_view Name)
{
   return TokenValue.is_identifier() and TokenValue.identifier() and
      std::string_view(strdata(TokenValue.identifier()), TokenValue.identifier()->len) IS Name;
}

ParserResult<tiri::PackageImportRequirement> AstBuilder::parse_import_requirement(
   const Token &ImportToken, std::string_view ImportName, bool ModuleInitialiser)
{
   Token version_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();

   if (not ModuleInitialiser) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken, version_token,
         "Local imports do not support version clauses");
   }
   if (auto error = tiri::validate_package_name(ImportName); error != tiri::PackageValidationError::OKAY) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken, ImportToken,
         std::string("Invalid versioned import name: ") +
            std::string(tiri::package_validation_error_text(error)));
   }

   std::string constraint_text;
   bool exact = false;
   if (this->ctx.check(TokenKind::String)) {
      GCstr *value = this->ctx.tokens().current().payload().as_string();
      constraint_text.assign(strdata(value), value->len);
      exact = true;
      this->ctx.tokens().advance();
   }
   else {
      bool need_comparison = true;
      while (need_comparison) {
         Token operation = this->ctx.tokens().current();
         std::string_view operation_text;
         switch (operation.kind()) {
            case TokenKind::Less:         operation_text = "<"; break;
            case TokenKind::LessEqual:    operation_text = "<="; break;
            case TokenKind::Greater:      operation_text = ">"; break;
            case TokenKind::GreaterEqual: operation_text = ">="; break;
            default:
               return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken, operation,
                  "Version range requires one of '<', '<=', '>' or '>='");
         }
         this->ctx.tokens().advance();
         Token value_token = this->ctx.tokens().current();
         if (not value_token.is(TokenKind::String)) {
            return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::ExpectedToken, value_token,
               "Version comparison requires a string literal");
         }
         GCstr *value = value_token.payload().as_string();
         if (not constraint_text.empty()) constraint_text.push_back(' ');
         constraint_text.append(operation_text);
         constraint_text.append(strdata(value), value->len);
         this->ctx.tokens().advance();

         if (this->ctx.match(TokenKind::AndToken).ok()) continue;
         if (this->ctx.check(TokenKind::Less) or this->ctx.check(TokenKind::LessEqual) or
             this->ctx.check(TokenKind::Greater) or this->ctx.check(TokenKind::GreaterEqual)) {
            return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken,
               this->ctx.tokens().current(), "Version comparisons must be separated by 'and'");
         }
         if (this->ctx.check(TokenKind::OrToken) or this->ctx.check(TokenKind::IsToken) or
             this->ctx.check(TokenKind::NotEqual) or this->ctx.check(TokenKind::Equals)) {
            return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken,
               this->ctx.tokens().current(), "Version comparisons support only the 'and' connector");
         }
         need_comparison = false;
      }
   }

   if (exact and this->ctx.check(TokenKind::AndToken)) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken,
         this->ctx.tokens().current(), "An exact version clause cannot contain 'and'");
   }
   if (exact and (this->ctx.check(TokenKind::OrToken) or this->ctx.check(TokenKind::IsToken) or
       this->ctx.check(TokenKind::NotEqual) or this->ctx.check(TokenKind::Equals))) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken,
         this->ctx.tokens().current(), "An exact version clause cannot contain another operator");
   }
   if (exact and (this->ctx.check(TokenKind::Less) or this->ctx.check(TokenKind::LessEqual) or
       this->ctx.check(TokenKind::Greater) or this->ctx.check(TokenKind::GreaterEqual))) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken,
         this->ctx.tokens().current(), "An exact version clause cannot contain range comparisons");
   }

   tiri::VersionConstraint constraint;
   if (auto error = tiri::parse_version_constraint(constraint_text, constraint); error) {
      return this->fail<tiri::PackageImportRequirement>(ParserErrorCode::UnexpectedToken, version_token,
         std::format("Invalid import version constraint at byte {}: {}", error.Offset,
            tiri::version_error_text(error.Error)));
   }
   return ParserResult<tiri::PackageImportRequirement>::success(
      { std::string(ImportName), std::move(constraint) });
}

ParserResult<ImportEntryPayload> AstBuilder::parse_import_entry(const Token &ImportToken, bool AllowAlias,
   bool *UsedAlias)
{
   kt::Log log(__FUNCTION__);

   if (UsedAlias) *UsedAlias = false;

   // Require a string literal for the library path

   Token path_token = this->ctx.tokens().current();
   if (not path_token.is(TokenKind::String)) {
      if (not AllowAlias and contextual_identifier(path_token, "version")) {
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, path_token,
            "Version clauses are permitted only on single-item imports");
      }

      CSTRING message = AllowAlias ? "Import path must be a string literal" :
         "Import list items must be string literals";
      return this->fail<ImportEntryPayload>(ParserErrorCode::ExpectedToken, path_token, message);
   }

   GCstr *path_str = path_token.payload().as_string();
   if (not path_str) {
      return this->fail<ImportEntryPayload>(ParserErrorCode::ExpectedToken, path_token, "Invalid import path");
   }

   std::string original_request(strdata(path_str), path_str->len);
   std::string_view mod_name(original_request);
   const bool module_initialiser = not mod_name.starts_with("./") and not mod_name.starts_with("../");
   this->ctx.tokens().advance();  // consume string

   std::optional<tiri::PackageImportRequirement> import_requirement;
   if (contextual_identifier(this->ctx.tokens().current(), "version") and
       this->ctx.tokens().current().span().line.lineNumber() IS path_token.span().line.lineNumber()) {
      if (not AllowAlias) {
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
            "Version clauses are permitted only on single-item imports");
      }
      auto parsed_requirement = this->parse_import_requirement(ImportToken, mod_name, module_initialiser);
      if (not parsed_requirement.ok()) {
         return ParserResult<ImportEntryPayload>::failure(parsed_requirement.error_ref());
      }
      import_requirement = std::move(parsed_requirement.value_ref());
   }

   log.branch("Library: %.*s", int(mod_name.size()), mod_name.data());

   // Check for 'as' alias syntax

   std::optional<Identifier> alias;
   Token as_token;
   if (this->ctx.check(TokenKind::AsToken)) {
      as_token = this->ctx.tokens().current();

      if (not AllowAlias) {
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, as_token,
            "Import lists do not support 'as' aliases");
      }

      this->ctx.tokens().advance();  // consume 'as'

      auto alias_result = this->ctx.expect_identifier(ParserErrorCode::ExpectedIdentifier);
      if (not alias_result.ok()) return ParserResult<ImportEntryPayload>::failure(alias_result.error_ref());

      alias = make_identifier(alias_result.value_ref());
      alias->has_const = true;  // Namespace alias is const
      if (UsedAlias) *UsedAlias = true;
   }

   if (alias and contextual_identifier(this->ctx.tokens().current(), "version")) {
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "A version clause must precede the 'as' alias");
   }

   if (import_requirement and alias and
       (this->ctx.check(TokenKind::AndToken) or this->ctx.check(TokenKind::Less) or
        this->ctx.check(TokenKind::LessEqual) or this->ctx.check(TokenKind::Greater) or
        this->ctx.check(TokenKind::GreaterEqual))) {
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "The 'as' alias must follow the complete version clause");
   }

   if (import_requirement and this->ctx.check(TokenKind::Comma)) {
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         "Version clauses are permitted only on single-item imports");
   }

   auto resolution = this->ctx.resolve_lib_to_path(mod_name, import_requirement ? &*import_requirement : nullptr);
   if (not resolution) {
      if (resolution.Detail IS "invalid-library-path") {
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, path_token,
            "Invalid library path");
      }
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, path_token,
         tiri::import_resolution_error({ mod_name, import_requirement ? &*import_requirement : nullptr }, resolution));
   }
   std::string path = resolution.Import.ResolvedPath;

   // Check for circular import

   if (this->ctx.is_importing(path)) {
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
         "Circular import detected: " + path);
   }
   lua_State *L = &this->ctx.lua();

   // Ordinary runtime roots may bind to a module whose initialiser has already completed in this state.  Persistent
   // cache production and diagnostics continue through source validation so their output remains self-contained.

   const ActiveImportModuleRecord *active_module = nullptr;
   if (module_initialiser and L->runtime_import_reuse_allowed and not this->ctx.lex().diagnose_mode and
       not this->cache_manifest() and
       ((this->ctx.lua().script->Flags & SCF::PROCESS_DOC) IS SCF::NIL)) {
      const auto options = tiri::cache::effective_compilation_options();
      const std::string contract = import_module_resolution_contract(
         TIRI_BUILD_COMMIT, options, original_request, path, true);
      active_module = find_active_import_module(&this->ctx.lua(), contract);
   }

   // Non-local modules are definitions owned by the root compilation.  Each source import remains a separate edge,
   // but a completed definition is reused without another lookup or parse.

   std::shared_ptr<ImportedModuleUnit> module_unit;
   bool module_already_imported = false;
   bool new_module_unit = false;
   bool reused_module = false;
   bool state_satisfied = false;
   if (module_initialiser) {
      ImportedModuleKey key { path, original_request, resolution.Import.SelectedVersion.value_or(""),
         resolution.Import.PackageManaged, true };
      module_unit = this->find_imported_module(key);
      if (module_unit) {
         if (module_unit->state IS ImportedModuleState::Resolving) {
            return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
               "Circular import detected: " + path);
         }

         if (module_unit->state IS ImportedModuleState::Failed) {
            return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
               "Imported module failed earlier in this compilation: " + path);
         }

         if (import_requirement) {
            tiri::PackageImportFailure failure;
            if (not tiri::check_package_import(*import_requirement, module_unit->declared_package, &failure)) {
               return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
                  tiri::package_import_error(*import_requirement, failure));
            }
         }

         std::string diagnostic;
         if (not tiri::check_resolved_package(resolution.Import, module_unit->declared_package, diagnostic)) {
            return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken, diagnostic);
         }
         reused_module = true;
      }
      else if (active_module) {
         module_unit = std::make_shared<ImportedModuleUnit>();
         module_unit->key = key;
         module_unit->module_identity = active_module->compiled_identity;
         module_unit->module_cache_identity.BuildIdentity = TIRI_BUILD_COMMIT;
         module_unit->module_cache_identity.LogicalRequest = original_request;
         module_unit->module_cache_identity.Source.ResolvedPath = path;
         module_unit->module_cache_identity.Options = tiri::cache::effective_compilation_options();
         module_unit->interface_artifact = active_module->interface_artifact;
         module_unit->declared_package = active_module->interface_artifact->descriptors().Package;
         module_unit->module_cache_identity.DeclaredPackage = module_unit->declared_package;
         module_unit->interface_prepared = true;
         module_unit->state = ImportedModuleState::InterfaceReady;
         state_satisfied = true;
         if (import_requirement) {
            tiri::PackageImportFailure failure;
            if (not tiri::check_package_import(*import_requirement, module_unit->declared_package, &failure)) {
               return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
                  tiri::package_import_error(*import_requirement, failure));
            }
         }

         std::string diagnostic;
         if (not tiri::check_resolved_package(resolution.Import, module_unit->declared_package, diagnostic)) {
            return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken, diagnostic);
         }

         this->register_imported_module(module_unit);
         new_module_unit = true;
      }
      else {
         module_unit = std::make_shared<ImportedModuleUnit>();
         module_unit->key = std::move(key);
         this->register_imported_module(module_unit);
         new_module_unit = true;
      }
   }

   tiri::import_cache::ModuleLookup module_lookup;
   std::vector<FuncState::DependencyDescriptor> module_dependencies;
   std::optional<tiri::PackageIdentity> declared_package;
   std::optional<tiri::DependencyRequirements> declared_requirements;
   std::unique_ptr<BlockStmt> imported_body;

   if (state_satisfied) {
      log.branch("Reusing active imported module '%s'", path.c_str());
      const auto &portable = module_unit->interface_artifact->descriptors();
      const tiri::import_cache::SourceDescriptor *primary = nullptr;
      for (const auto &source : portable.Sources) {
         if (source.ResolvedPath IS path and source.LogicalRequest IS original_request) {
            primary = &source;
            break;
         }
      }

      if (not primary) {
         this->discard_imported_module(module_unit->key);
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
            "Active imported module has no matching source descriptor: " + path);
      }

      const uint8_t parent_index = this->ctx.lex().current_file_index;
      const BCLine import_line = ImportToken.span().line.lineNumber();
      std::string primary_path = primary->ResolvedPath;
      uint8_t primary_index = register_file_source(L, primary_path, primary->Filename,
         BCLine(primary->FirstLine), BCLine(primary->TotalLines), parent_index, import_line);
      const uint8_t primary_descriptor = this->record_import_source(primary->ResolvedPath, primary->Filename,
         primary->DeclaredNamespace, BCLine(primary->TotalLines), this->ctx.lex().current_source_descriptor,
         import_line, primary_index);

      if (not primary->DeclaredNamespace.empty()) {
         set_file_source_namespace(L, primary_index, primary->DeclaredNamespace);
      }

      module_unit->file_source_idx = primary_index;

      for (const auto &source : portable.Sources) {
         if (&source IS primary) continue;
         auto existing = find_file_source(L, source.ResolvedPath);
         std::string source_path = source.ResolvedPath;
         uint8_t source_index = existing.has_value() ? existing.value() :
            register_file_source(L, source_path, source.Filename, BCLine(source.FirstLine),
               BCLine(source.TotalLines), primary_index, BCLine(source.ImportLine ? source.ImportLine : 1));
         if (not source.DeclaredNamespace.empty()) {
            set_file_source_namespace(L, source_index, source.DeclaredNamespace);
         }
         (void)this->record_import_source(source.ResolvedPath, source.Filename, source.DeclaredNamespace,
            BCLine(source.TotalLines), primary_descriptor, BCLine(source.ImportLine ? source.ImportLine : 1),
            source_index);
      }

      std::string diagnostic;
      module_unit->installed_interface = InstalledImportInterface::create(
         this->ctx, module_unit->interface_artifact, diagnostic);
      if (not module_unit->installed_interface) {
         this->discard_imported_module(module_unit->key);
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
            diagnostic.empty() ? "Cannot install active imported-module interface" : diagnostic);
      }
      this->track_installed_declarations(*module_unit->installed_interface);
   }
   else if (reused_module) {
      if (auto *manifest = this->cache_manifest()) {
         manifest->ResolutionInputs.push_back({ original_request, this->cache_context_path(), path,
            import_requirement ? import_requirement->Constraint.Original : std::string(),
            resolution.Import.SelectedVersion.value_or(""), resolution.Import.PackageManaged });
         manifest->Imports.push_back({ this->cache_context_path(), original_request,
            module_unit->module_cache_identity.Source });
      }
      const FileSource *source = get_file_source(&this->ctx.lua(), module_unit->file_source_idx);
      if (source) {
         (void)this->record_import_source(path, source->filename, source->declared_namespace,
            source->total_lines.lineNumber(), this->ctx.lex().current_source_descriptor,
            ImportToken.span().line.lineNumber(), module_unit->file_source_idx);
      }
   }
   else {
      if (module_unit) this->root_builder()->ctx.lex().imported_module_counters.lookup_attempts++;
      auto parsed = this->parse_imported_file(
         path, original_request, resolution.Import, ImportToken, module_initialiser,
         module_initialiser ? &module_lookup : nullptr,
         module_initialiser ? &module_dependencies : nullptr, module_initialiser ? &declared_package : nullptr,
         module_initialiser ? &declared_requirements : nullptr, &import_requirement);
      if (not parsed.ok()) {
         if (module_unit) {
            module_unit->state = ImportedModuleState::Failed;
            this->discard_imported_module(module_unit->key);
         }
         return ParserResult<ImportEntryPayload>::failure(parsed.error_ref());
      }
      imported_body = std::move(parsed.value_ref());

      if (import_requirement) {
         tiri::PackageImportFailure failure;
         if (not tiri::check_package_import(*import_requirement, declared_package, &failure)) {
            if (module_unit) {
               module_unit->state = ImportedModuleState::Failed;
               this->discard_imported_module(module_unit->key);
            }
            return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
               tiri::package_import_error(*import_requirement, failure));
         }
      }
      std::string diagnostic;
      if (not tiri::check_resolved_package(resolution.Import, declared_package, diagnostic)) {
         if (module_unit) {
            module_unit->state = ImportedModuleState::Failed;
            this->discard_imported_module(module_unit->key);
         }
         return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken, diagnostic);
      }
   }

   // Look up the FileSource index and namespace for this import (registered during parse_imported_file)

   auto file_idx = find_file_source(L, path);
   std::string default_ns;

   if (file_idx.has_value()) {
      const FileSource *source = get_file_source(L, file_idx.value());
      if (source) default_ns = source->declared_namespace;
   }

   // If using 'as' alias, the library must declare a namespace

   if (alias and default_ns.empty()) {
      if (new_module_unit) this->discard_imported_module(module_unit->key);
      return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, as_token,
         std::string("Cannot use 'as' alias: library '") + original_request + "' does not declare a namespace");
   }

   if (module_initialiser) module_already_imported = this->import_seen_this_unit(module_unit->key);

   // Determine final namespace name (alias takes precedence)

   std::string final_ns;
   if (alias) final_ns = std::string(strdata(alias->symbol), alias->symbol->len);
   else if (not default_ns.empty()) final_ns = default_ns;

   ImportEntryPayload entry;
   entry.lib_path = path;
   entry.package_requirement = std::move(import_requirement);
   if (module_initialiser) {
      entry.module_unit = module_unit;
      if (not reused_module and not state_satisfied) {
         module_unit->module_cache_hit = module_lookup.Cached.CacheHit;
         if (not module_unit->module_cache_hit) {
            module_unit->module_cache_miss_reason = module_lookup.Cached.CacheMissReason;
            this->root_builder()->ctx.lex().imported_module_counters.source_parses++;
         }
         module_unit->body = std::shared_ptr<BlockStmt>(std::move(imported_body));
         module_unit->module_dependencies = std::move(module_dependencies);
         module_unit->declared_package = std::move(declared_package);
         module_unit->dependency_requirements = std::move(declared_requirements);
         module_unit->file_source_idx = file_idx.value_or(0);

         if (module_unit->module_cache_hit) {
            module_unit->module_cache_identity = std::move(module_lookup.Cached.CompilationIdentity);
            module_unit->declared_package = module_unit->module_cache_identity.DeclaredPackage;
            module_unit->module_identity = module_unit->module_cache_identity.CompiledIdentity;
            module_unit->cache_artifact = module_lookup.Artifact;
            module_unit->interface_artifact = std::move(module_lookup.Cached.CompileTimeInterface);
            std::string diagnostic;
            module_unit->installed_interface = InstalledImportInterface::create(
               this->ctx, module_unit->interface_artifact, diagnostic);

            if (not module_unit->installed_interface) {
               module_unit->state = ImportedModuleState::Failed;
               this->discard_imported_module(module_unit->key);
               return this->fail<ImportEntryPayload>(ParserErrorCode::UnexpectedToken, ImportToken,
                  diagnostic.empty() ? "Cannot install imported-module interface" : diagnostic);
            }
            this->track_installed_declarations(*module_unit->installed_interface);
         }
         else module_unit->module_cache_identity = std::move(module_lookup.ExpectedIdentity);
         module_unit->state = ImportedModuleState::Parsed;
      }

      if (module_unit->installed_interface) {
         for (const auto &exported : module_unit->installed_interface->bindings()) {
            if (exported.Name.find('.') != std::string::npos or
                module_unit->installed_interface->is_namespace(exported.Name)) continue;
            GCstr *name = this->ctx.lex().keepstr(exported.Name);
            if (exported.Kind IS tiri::import_cache::ExportKind::EXTERN) {
               this->ctx.func().external_symbols.insert(name);
            }
            else {
               this->ctx.func().declared_globals.insert(name);
               if (exported.IsConst) this->ctx.func().const_globals.insert(name);
            }
         }
      }
   }
   else entry.inlined_body = std::move(imported_body);

   entry.module_initialiser = module_initialiser;
   entry.module_already_imported = module_already_imported;
   entry.state_satisfied = state_satisfied;

   if (file_idx.has_value()) entry.file_source_idx = file_idx.value();

   // If we have a namespace (either from alias or default), set up the namespace binding

   if (not final_ns.empty()) {
      Identifier ns_id;
      ns_id.symbol    = this->ctx.lex().keepstr(final_ns);
      ns_id.span      = ImportToken.span();
      ns_id.has_const = true;
      entry.namespace_name = std::move(ns_id);
      entry.default_namespace = default_ns;  // Store original for _LIB lookup
   }

   return ParserResult<ImportEntryPayload>::success(std::move(entry));
}

//********************************************************************************************************************
// Parses import statements: import 'library' [, 'library'...] [as alias for single imports only]

ParserResult<StmtNodePtr> AstBuilder::parse_import()
{
   Token import_token = this->ctx.tokens().current();

   // Import statements must be at the top level of the script

   if (not this->at_top_level()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, import_token,
         "Use of 'import' is not permitted inside function blocks");
   }

   this->ctx.tokens().advance();  // consume 'import'

   ImportStmtPayload payload;

   bool first_used_alias = false;
   auto first_entry = this->parse_import_entry(import_token, true, &first_used_alias);
   if (not first_entry.ok()) return ParserResult<StmtNodePtr>::failure(first_entry.error_ref());
   payload.entries.push_back(std::move(first_entry.value_ref()));

   if (this->ctx.check(TokenKind::Comma) and
       (first_used_alias or payload.entries.front().package_requirement.has_value())) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, this->ctx.tokens().current(),
         first_used_alias ? "Import lists do not support 'as' aliases" :
            "Version clauses are permitted only on single-item imports");
   }

   while (this->ctx.match(TokenKind::Comma).ok()) {
      auto entry = this->parse_import_entry(import_token, false);
      if (not entry.ok()) return ParserResult<StmtNodePtr>::failure(entry.error_ref());
      payload.entries.push_back(std::move(entry.value_ref()));
   }

   auto stmt = std::make_unique<StmtNode>(AstNodeKind::ImportStmt, import_token.span());
   stmt->data = std::move(payload);
   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Parses namespace statements: namespace name [{ ... } | function ... end | thunk ... end]

ParserResult<StmtNodePtr> AstBuilder::parse_namespace()
{
   kt::Log log(__FUNCTION__);

   Token ns_token = this->ctx.tokens().current();

   // Namespace must be at top level
   if (not this->at_top_level()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, ns_token, "'namespace' must be at library level");
   }

   this->ctx.tokens().advance();  // consume 'namespace'

   Token name_token = this->ctx.tokens().current();
   if (name_token.is(TokenKind::String)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, name_token,
         "Namespace names are identifiers; remove the quotes");
   }
   if (name_token.kind() != TokenKind::Identifier or not name_token.identifier()) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedIdentifier, name_token,
         "Namespace name must be an identifier");
   }

   GCstr *name_str = name_token.identifier();
   std::string_view ns_name(strdata(name_str), name_str->len);
   this->ctx.tokens().advance();  // consume identifier

   log.detail("Namespace: %.*s", int(ns_name.size()), ns_name.data());

   lua_State *L = &this->ctx.lua();
   uint8_t current_file_index = this->ctx.lex().current_file_index;

   if (this->source_namespace_declared) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, name_token,
         "A source file can only declare one namespace");
   }
   this->source_namespace_declared = true;

   // Namespace conflicts are permitted - common namespaces like gui have many interlinking parts.
   auto existing_file = find_file_source_by_namespace(L, std::string(ns_name));
   if (existing_file.has_value() and existing_file.value() != current_file_index) {
      log.detail("Note: namespace '%.*s' already defined by another library", int(ns_name.size()), ns_name.data());
   }

   // Record the namespace in both the runtime diagnostic record and the compilation-unit manifest.
   set_file_source_namespace(L, current_file_index, std::string(ns_name));
   this->record_source_namespace(ns_name);

   NamespaceStmtPayload payload;
   payload.name = make_identifier(name_token);
   payload.name.has_const = true;

   Token initialiser_token = this->ctx.tokens().current();
   if (initialiser_token.kind() IS TokenKind::LeftBrace) {
      auto initialiser = this->parse_table_literal(false);
      if (not initialiser.ok()) return ParserResult<StmtNodePtr>::failure(initialiser.error_ref());
      payload.initialiser = std::move(initialiser.value_ref());
   }
   else if ((initialiser_token.kind() IS TokenKind::Function or
             initialiser_token.kind() IS TokenKind::ThunkToken) and
            this->ctx.tokens().peek(1).kind() IS TokenKind::LeftParen) {
      bool is_thunk = initialiser_token.kind() IS TokenKind::ThunkToken;
      this->ctx.tokens().advance();
      auto initialiser = this->parse_function_literal(initialiser_token, is_thunk, name_str);
      if (not initialiser.ok()) return ParserResult<StmtNodePtr>::failure(initialiser.error_ref());
      if (is_thunk) {
         auto *function = std::get_if<FunctionExprPayload>(&initialiser.value_ref()->data);
         if (function and function->parameters.empty()) {
            SourceSpan span = initialiser.value_ref()->span;
            ExprNodeList arguments;
            initialiser.value_ref() = make_call_expr(
               span, std::move(initialiser.value_ref()), std::move(arguments), false);
         }
      }
      payload.initialiser = std::move(initialiser.value_ref());
   }
   else if (initialiser_token.span().line IS name_token.span().line and
            initialiser_token.kind() != TokenKind::Semicolon and
            initialiser_token.kind() != TokenKind::EndOfFile) {
      return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, initialiser_token,
         "Namespace initialisers must be table, function or thunk literals");
   }

   payload.mode = payload.initialiser ? NamespaceDeclarationMode::Create : NamespaceDeclarationMode::Join;
   auto stmt = std::make_unique<StmtNode>(AstNodeKind::NamespaceStmt, ns_token.span());
   stmt->data = std::move(payload);

   return ParserResult<StmtNodePtr>::success(std::move(stmt));
}

//********************************************************************************************************************
// Reads a file and parses its contents, returning the parsed block.  Local imports inline the block at compile time;
// non-local imports compile it as a source-backed module initialiser.
//
// Each imported file is registered with a unique FileSource index for accurate error reporting.
// The file index is encoded in the upper 8 bits of BCLine values.

ParserResult<std::unique_ptr<BlockStmt>> AstBuilder::parse_imported_file(
   std::string &Path, std::string_view Library, const tiri::ResolvedImport &Resolution,
   const Token &ImportToken, bool ModuleInitialiser,
   tiri::import_cache::ModuleLookup *Lookup,
   std::vector<FuncState::DependencyDescriptor> *ModuleDependencies,
   std::optional<tiri::PackageIdentity> *DeclaredPackage,
   std::optional<tiri::DependencyRequirements> *DeclaredRequirements,
   const std::optional<tiri::PackageImportRequirement> *ImportRequirement)
{
   kt::Log log(__FUNCTION__);

   lua_State *L = &this->ctx.lua();

   // A module's cache identity is assembled from the observations made while parsing its body.  A root without a
   // whole-script manifest (e.g. a statement) receives a module-scoped capture so that the published identity is
   // complete and the body parses exactly as it would under a source-backed root.  Nested modules share the capture.

   // The root lexer owns the storage so that load() can release it even when SEH skips this guard.

   struct ModuleCaptureGuard {
      lua_State *Lua = nullptr;
      ~ModuleCaptureGuard() { if (Lua) Lua->cache_manifest_capture = nullptr; }
   } module_capture_guard;

   if (ModuleInitialiser and not this->cache_manifest()) {
      auto &module_capture = this->root_builder()->ctx.lex().module_cache_capture;
      L->cache_manifest_capture = &module_capture.emplace();
      module_capture_guard.Lua = L;
   }

   auto *manifest = this->cache_manifest();
   const size_t import_start      = manifest ? manifest->Imports.size() : 0;
   const size_t conditional_start = manifest ? manifest->ConditionalInputs.size() : 0;
   const std::string parent_path  = this->cache_context_path();

   if (manifest) {
      manifest->ResolutionInputs.push_back({ std::string(Library), parent_path, Path,
         ImportRequirement and *ImportRequirement ? (*ImportRequirement)->Constraint.Original : std::string(),
         Resolution.SelectedVersion.value_or(""), Resolution.PackageManaged });
   }

   // The edge above belongs to the importer.  The module identity starts with observations made while parsing the
   // imported source so that loading the same immutable source from another parent produces the same identity.
   const size_t resolution_start = manifest ? manifest->ResolutionInputs.size() : 0;
   const bool local_seen = not ModuleInitialiser and this->local_import_seen(kt::strihash(Path));

   const bool cache_allowed = ModuleInitialiser and Lookup and
      ((L->script->Flags & SCF::PROCESS_DOC) IS SCF::NIL);

   if (cache_allowed) {
      kt::Log log(__FUNCTION__);
      log.branch("Checking cache for library %.*s", int(Library.size()), Library.data());
      tiri::import_cache::CompilationRequest request;
      request.ExpectedIdentity.BuildIdentity = TIRI_BUILD_COMMIT;
      request.ExpectedIdentity.LogicalRequest.assign(Library);
      request.ExpectedIdentity.Source.ResolvedPath = Path;
      request.ExpectedIdentity.Options = tiri::cache::effective_compilation_options();
      request.ExpectedIdentity.ImportedRoot = true;

      if (auto error = this->validation_session().ensure_validated(request, *Lookup); error != ERR::Okay) {
         return this->fail<std::unique_ptr<BlockStmt>>(ParserErrorCode::UnexpectedToken, ImportToken,
            "Cannot read imported file: " + Path);
      }

      if (Lookup->Cached.CacheHit) {
         if (DeclaredPackage) *DeclaredPackage = Lookup->Cached.CompilationIdentity.DeclaredPackage;
         if (ImportRequirement and *ImportRequirement) {
            tiri::PackageImportFailure failure;
            const auto &identity = Lookup->Cached.CompilationIdentity.DeclaredPackage;
            if (not tiri::check_package_import(**ImportRequirement, identity, &failure)) {
               return this->fail<std::unique_ptr<BlockStmt>>(ParserErrorCode::UnexpectedToken, ImportToken,
                  tiri::package_import_error(**ImportRequirement, failure));
            }
         }
         std::string diagnostic;
         if (not tiri::check_resolved_package(Resolution,
             Lookup->Cached.CompilationIdentity.DeclaredPackage, diagnostic)) {
            return this->fail<std::unique_ptr<BlockStmt>>(
               ParserErrorCode::UnexpectedToken, ImportToken, diagnostic);
         }
         BCLine source_lines = 1;
         for (char c : Lookup->Source) if (c IS '\n') source_lines++;
         std::string filename = Path;
         auto pos = Path.find_last_of("/\\:");
         if (pos != std::string::npos) filename = Path.substr(pos + 1);
         uint8_t parent_index = this->ctx.lex().current_file_index;
         BCLine import_line = ImportToken.span().line.lineNumber();

         uint8_t new_file_index = register_file_source(L, Path, filename, 1, source_lines, parent_index, import_line);

         const auto &artifact = *Lookup->Artifact;
         const std::string_view declared_namespace = artifact.Sources.empty() ? std::string_view() :
            std::string_view(artifact.Sources.front().DeclaredNamespace);
         const uint8_t source_descriptor = this->record_import_source(Path, filename, declared_namespace,
            source_lines, this->ctx.lex().current_source_descriptor, import_line, new_file_index);
         if (not declared_namespace.empty()) {
            set_file_source_namespace(L, new_file_index, std::string(declared_namespace));
         }
         this->register_cached_module_sources(artifact, new_file_index, source_descriptor);

         // Dependency fragments are linked from their own cache entries, so register their sources here for
         // diagnostics and for the final compilation's source map.  Each module is registered once per walk.

         std::unordered_set<std::string_view> registered { artifact.CompiledIdentity };
         std::vector<const tiri::import_cache::CachedModuleArtifact *> pending { &artifact };
         while (not pending.empty()) {
            const auto *importer = pending.back();
            pending.pop_back();
            for (size_t i = 0; i < importer->References.size(); ++i) {
               const auto &dependency = *importer->Dependencies[i];
               if (not registered.insert(dependency.CompiledIdentity).second) continue;
               const auto &reference = importer->References[i];
               const auto &parent_source = importer->Sources[reference.ParentSource];
               const uint8_t runtime_parent = find_file_source(L, parent_source.ResolvedPath).value_or(new_file_index);
               const auto &compilation_sources = this->root_builder()->ctx.lex().compilation_sources;
               const auto parent_record = std::ranges::find(compilation_sources, parent_source.ResolvedPath,
                  &CompilationSourceRecord::canonical_path);
               const uint8_t descriptor_parent = parent_record IS compilation_sources.end() ? source_descriptor :
                  uint8_t(parent_record - compilation_sources.begin());

               const auto &primary = dependency.Sources.front();
               std::string primary_path = primary.ResolvedPath;
               const BCLine dependency_import_line(int32_t(reference.ImportLine));
               const uint8_t runtime_index = register_file_source(L, primary_path, primary.Filename,
                  BCLine(primary.FirstLine), BCLine(primary.TotalLines), runtime_parent, dependency_import_line);
               if (not primary.DeclaredNamespace.empty()) {
                  set_file_source_namespace(L, runtime_index, primary.DeclaredNamespace);
               }
               const uint8_t descriptor = this->record_import_source(primary.ResolvedPath, primary.Filename,
                  primary.DeclaredNamespace, BCLine(primary.TotalLines), descriptor_parent, dependency_import_line,
                  runtime_index);
               this->register_cached_module_sources(dependency, runtime_index, descriptor);
               pending.push_back(&dependency);
            }
         }

         if (auto manifest = this->cache_manifest()) {
            manifest->Imports.push_back({ parent_path, std::string(Library), Lookup->ExpectedIdentity.Source });
         }
         return ParserResult<std::unique_ptr<BlockStmt>>::success(make_block(ImportToken.span(), {}));
      }
   }

   // Runtime loadFile() compilations share imports with the existing state.  Re-emitting an imported body would
   // execute its initialisation again and replace namespace tables, losing extensions installed by other libraries.
   // SaveToObject compiles in a fresh state, so this reuse does not omit dependencies from public bytecode exports.
   // A non-local module must retain its inline helpers even if the caller already loaded them: its cached initialiser
   // must also run independently in a fresh state.
   // Diagnose mode still needs the real body on each validation; only deduplicate within that compilation and reuse
   // the existing FileSource index.  Validation never emits or executes the imported initialisation.

   auto existing_index = find_file_source(L, Path);
   if (existing_index.has_value()) {
      const auto &sources = this->root_builder()->ctx.lex().compilation_sources;
      const bool previous_compilation = std::ranges::none_of(sources, [&](const auto &Source) {
         return Source.canonical_path IS Path;
      });
      if (local_seen or
          (not ModuleInitialiser and not this->unit_builder()->module_initialiser and
           previous_compilation and not this->ctx.lex().diagnose_mode and not this->cache_manifest())) {
         if (auto manifest = this->cache_manifest()) {
            auto previous = std::ranges::find_if(manifest->Imports, [&](const auto &Import) {
               return Import.Source.ResolvedPath IS Path;
            });
            if (previous != manifest->Imports.end()) {
               manifest->Imports.push_back({ parent_path, std::string(Library), previous->Source });
            }
         }
         log.detail("Library %.*s already imported (file index %d)", int(Library.size()), Library.data(), existing_index.value());
         return ParserResult<std::unique_ptr<BlockStmt>>::success(make_block(ImportToken.span(), {}));
      }
      log.branch("Re-parsing '%.*s' for diagnostics (file index %d)", int(Library.size()), Library.data(), existing_index.value());
   }
   else log.branch("Importing '%.*s' from %s", int(Library.size()), Library.data(), Path.c_str());

   // Push this file onto the import stack to detect circular imports
   this->ctx.push_import(Path);

   std::string source;
   int64_t file_size = 0;
   int64_t modified_hint = 0;
   if (cache_allowed) {
      source = std::move(Lookup->Source);
      file_size = int64_t(source.size());
      modified_hint = Lookup->ExpectedIdentity.Source.ModifiedHint;
   }
   else {
      objFile::create file = { fl::Path(Path), fl::Flags(FL::READ) };
      if (not file.ok() or file->getSize(file_size) != ERR::Okay or file_size < 0 or
          file_size > int64_t(std::numeric_limits<int>::max())) {
         this->ctx.pop_import();
         return this->fail<std::unique_ptr<BlockStmt>>(ParserErrorCode::UnexpectedToken, ImportToken,
            "Cannot open imported file: " + Path);
      }
      source.assign(size_t(file_size), '\0');
      int64_t total = 0;
      while (total < file_size) {
         int bytes_read = 0;
         auto output = std::span((int8_t *)source.data() + total, size_t(file_size - total));
         ERR error = file->read(output, &bytes_read);
         if (error != ERR::Okay or bytes_read <= 0) {
            this->ctx.pop_import();
            return this->fail<std::unique_ptr<BlockStmt>>(ParserErrorCode::UnexpectedToken, ImportToken,
               "Cannot read imported file: " + Path);
         }
         total += bytes_read;
      }
      int64_t final_size = 0;
      if (file->getSize(final_size) != ERR::Okay or final_size != file_size) {
         this->ctx.pop_import();
         return this->fail<std::unique_ptr<BlockStmt>>(ParserErrorCode::UnexpectedToken, ImportToken,
            "Imported file changed while being read: " + Path);
      }
      file->getTimestamp(modified_hint);
   }

   std::string_view compiled_source = source;
   if ((compiled_source.size() >= 3) and (compiled_source[0] IS '\xef') and
       (compiled_source[1] IS '\xbb') and (compiled_source[2] IS '\xbf')) compiled_source.remove_prefix(3);
   else if ((compiled_source.size() >= 2) and
            ((compiled_source[0] IS '\xfe' and compiled_source[1] IS '\xff') or
             (compiled_source[0] IS '\xff' and compiled_source[1] IS '\xfe'))) compiled_source.remove_prefix(2);
   if (compiled_source.data() != source.data()) source.assign(compiled_source);

   if (auto manifest = this->cache_manifest()) {
      manifest->Imports.push_back({
         parent_path,
         std::string(Library),
         { Path, uint64_t(source.size()), modified_hint, tiri::cache::content_digest(source) }
      });
   }

   // Count source lines for FileSource metadata
   BCLine source_lines = 1;
   for (char c : source) {
      if (c IS '\n') source_lines++;
   }

   // Extract filename from path for display

   std::string filename = Path;
   auto pos = Path.find_last_of("/\\:");
   if (pos != std::string::npos) filename = Path.substr(pos + 1);

   // Get the parent file's index and the line where import occurred

   uint8_t parent_index = this->ctx.lex().current_file_index;
   BCLine import_line = ImportToken.span().line.lineNumber();  // Decode line from parent's encoded BCLine

   // Register this imported file with FileSource tracking, or reuse the existing entry when re-parsing a cached
   // import in diagnose mode.

   uint8_t new_file_index = existing_index.has_value() ? existing_index.value()
      : register_file_source(L, Path, filename, 1, source_lines, parent_index, import_line);
   const uint8_t source_descriptor = this->record_import_source(
      Path, filename, {}, source_lines, this->ctx.lex().current_source_descriptor, import_line, new_file_index);

   if (file_size IS 0) {
      this->ctx.pop_import();
      return ParserResult<std::unique_ptr<BlockStmt>>::success(make_block(ImportToken.span(), {}));
   }

   if (cache_allowed) this->root_builder()->ctx.lex().import_cache_counters.SourceCompilations++;

   // RAII guard handles cleanup on normal path; lua_load handles SEH error path
   ImportLexerGuard import_guard(L, source, std::string("@") + Path);
   LexState *import_lex = import_guard.get();

   import_lex->current_file_index = new_file_index; // Set the file index for this imported file
   import_lex->current_source_descriptor = source_descriptor;
   import_lex->diagnose_mode = this->ctx.lex().diagnose_mode;  // Propagate diagnose mode from parent

   // Set chunk_name for error reporting (normally done in lj_parse for the main file)
   import_lex->chunk_name = lj_str_newz(L, import_lex->chunk_arg);

   // Keep the imported chunk name alive while parsing.  LexState stores a raw GCstr pointer, so leaving this value
   // unanchored allows a collection to recycle it and corrupt immediate lexer diagnostics.
   setstrV(L, L->top, import_lex->chunk_name);
   incr_top(L);

   // Point the FuncState to the new lexer temporarily
   FuncState &fs = this->ctx.func();
   LexState *saved_ls = fs.ls;
   fs.ls = import_lex;

   // Initialize the import lexer
   import_lex->fs = &fs;
   import_lex->L = L;

   // Create a temporary parser context for the imported file
   ParserContext import_ctx(*import_lex, fs, *L, ParserAllocator::from(L), this->ctx.config());
   import_ctx.set_error_rollback_callback(rollback_ast_builder_constants, this);

   // Copy the import stack to the child context for circular detection
   for (const auto& imported_path : this->ctx.import_stack()) {
      import_ctx.push_import(imported_path);
   }

   import_lex->next(); // Prime the lexer

   // Parse the imported compilation unit, including its metadata preamble.
   AstBuilder import_builder(import_ctx, this, ModuleInitialiser,
      Lookup ? Lookup->ExpectedIdentity.ExpectedPackage : std::nullopt,
      ImportRequirement ? *ImportRequirement : std::nullopt,
      Resolution.PackageManaged ? std::optional<tiri::ResolvedImport>(Resolution) : std::nullopt);
   auto result = import_builder.parse_compilation_unit();

   // The imported file is its own compilation unit for module namespace purposes, so its dependency activations are
   // completed here rather than by the parent's parse_chunk().

   if (result.ok()) {
      if (DeclaredPackage) *DeclaredPackage = import_builder.package_identity();
      if (DeclaredRequirements) *DeclaredRequirements = import_builder.dependency_requirements();
      import_builder.prepend_implicit_dependencies(*result.value_ref());
      import_builder.finalise_module_dependencies();
      if (ModuleDependencies) {
         *ModuleDependencies = std::move(import_builder.published_module_descriptors);
      }
      if (Lookup and manifest) {
         for (size_t i = import_start; i < manifest->Imports.size(); ++i) {
            const auto &item = manifest->Imports[i];
            if (item.Source.ResolvedPath IS Path and item.OriginalRequest IS Library) continue;
            Lookup->ExpectedIdentity.LocalImports.push_back({
               item.ParentPath, item.OriginalRequest, item.Source
            });
         }
         Lookup->ExpectedIdentity.ResolutionInputs.assign(
            manifest->ResolutionInputs.begin() + resolution_start, manifest->ResolutionInputs.end());
         Lookup->ExpectedIdentity.ConditionalInputs.assign(
            manifest->ConditionalInputs.begin() + conditional_start, manifest->ConditionalInputs.end());
      }
   }

   L->top--; // Release the imported chunk-name anchor.

   fs.ls = saved_ls; // Restore the parent FuncState's lexer reference
   // import_guard destructor handles cleanup

   this->ctx.pop_import();

   // Merge the child context's diagnostics into the parent so that diagnose-mode errors and warnings collected
   // while parsing the imported file survive with their own file_index (the child collector is discarded below).

   for (const auto &entry : import_ctx.diagnostics().entries()) {
      this->ctx.diagnostics().report(entry);
   }

   if (not result.ok()) {
      // Prepend import context to error message
      ParserError error = result.error_ref();
      error.message = "in imported file '" + Path + "': " + error.message;
      return ParserResult<std::unique_ptr<BlockStmt>>::failure(error);
   }

   this->adopt_registered_enum_constants(import_builder);
   this->adopt_registered_structs(import_builder);

   return result;
}

//********************************************************************************************************************

uint8_t AstBuilder::record_import_source(const std::string &Path, const std::string &Filename,
   std::string_view DeclaredNamespace, BCLine SourceLines, uint8_t Parent, BCLine ImportLine, uint8_t RuntimeIndex)
{
   AstBuilder *root = this->root_builder();
   auto &sources = root->ctx.lex().compilation_sources;
   auto existing = std::ranges::find(sources, Path, &CompilationSourceRecord::canonical_path);

   if (existing != sources.end()) return uint8_t(existing - sources.begin());
   if (sources.size() >= FILESOURCE_MAX_COUNT) return FILESOURCE_OVERFLOW_INDEX;

   sources.push_back(CompilationSourceRecord{
      .role               = CompilationSourceRole::Import,
      .canonical_path     = Path,
      .display_filename   = Filename,
      .declared_namespace = std::string(DeclaredNamespace),
      .first_line         = 1,
      .total_lines        = SourceLines,
      .import_line        = ImportLine,
      .runtime_index      = RuntimeIndex,
      .parent             = Parent
   });

   return uint8_t(sources.size() - 1);
}

//********************************************************************************************************************
// Registers the relative-import sources carried by one cached module fragment.  The fragment's first source is the
// module itself and has already been registered by the caller as PrimaryIndex and PrimaryDescriptor.

void AstBuilder::register_cached_module_sources(const tiri::import_cache::CachedModuleArtifact &Artifact,
   uint8_t PrimaryIndex, uint8_t PrimaryDescriptor)
{
   lua_State *L = &this->ctx.lua();
   auto &compilation_sources = this->root_builder()->ctx.lex().compilation_sources;
   for (size_t i = 1; i < Artifact.Sources.size(); ++i) {
      const auto &cached_source = Artifact.Sources[i];
      const auto parent_source = std::ranges::find(Artifact.Sources, cached_source.ParentResolvedPath,
         &tiri::import_cache::SourceDescriptor::ResolvedPath);
      const uint8_t runtime_parent = parent_source IS Artifact.Sources.end() ? PrimaryIndex :
         find_file_source(L, parent_source->ResolvedPath).value_or(PrimaryIndex);
      const auto parent_record = std::ranges::find(compilation_sources, cached_source.ParentResolvedPath,
         &CompilationSourceRecord::canonical_path);
      const uint8_t descriptor_parent = parent_record IS compilation_sources.end() ? PrimaryDescriptor :
         uint8_t(parent_record - compilation_sources.begin());
      auto existing = find_file_source(L, cached_source.ResolvedPath);
      std::string cached_path = cached_source.ResolvedPath;
      const BCLine cached_import_line(cached_source.ImportLine ? cached_source.ImportLine : 1);
      const uint8_t runtime_index = existing.has_value() ? existing.value() :
         register_file_source(L, cached_path, cached_source.Filename, BCLine(cached_source.FirstLine),
            BCLine(cached_source.TotalLines), runtime_parent, cached_import_line, true);

      if (not cached_source.DeclaredNamespace.empty()) {
         set_file_source_namespace(L, runtime_index, cached_source.DeclaredNamespace);
      }
      (void)this->record_import_source(cached_source.ResolvedPath, cached_source.Filename,
         cached_source.DeclaredNamespace, BCLine(cached_source.TotalLines), descriptor_parent,
         cached_import_line, runtime_index);
   }
}

//********************************************************************************************************************

void AstBuilder::record_source_namespace(std::string_view Namespace)
{
   AstBuilder *root = this->root_builder();
   auto &sources = root->ctx.lex().compilation_sources;
   const uint8_t descriptor = this->ctx.lex().current_source_descriptor;
   if (descriptor < sources.size()) sources[descriptor].declared_namespace.assign(Namespace);
}

//********************************************************************************************************************
// Skips tokens until a matching @end is found, handling nested @if/@end blocks.  Called when the @if condition
// evaluates to false.

void AstBuilder::skip_to_compile_end()
{
   kt::Log log(__FUNCTION__);

   int depth = 1;  // Already consumed one @if

   while (depth > 0) {
      Token current = this->ctx.tokens().current();

      if (current.is(TokenKind::EndOfFile)) {
         // Unclosed @if - emit error and return
         this->ctx.emit_error(ParserErrorCode::UnexpectedToken, current, "Unclosed @if - expected @end");
         return;
      }

      if (current.is(TokenKind::CompileIf)) {
         depth++;
         log.detail("Found nested @if, depth now %d", depth);
      }
      else if (current.is(TokenKind::CompileEnd)) {
         depth--;
         log.detail("Found @end, depth now %d", depth);
      }

      this->ctx.tokens().advance();
   }
}

//********************************************************************************************************************
// Parses compile-time conditional: @if(condition) ... @end
//
// Supported conditions:
//   @if(imported=true)     - Include block only when file is being imported
//   @if(imported=false)    - Include block only when file is the main script
//   @if(debug=true)        - Include block only when log level > 0 (debugging enabled)
//   @if(debug=false)       - Include block only when log level == 0 (no debugging)
//   @if(platform="name")   - Include block only when platform matches (windows, linux, osx, native)
//   @if(exists="path")     - Include block only if file/folder exists (relative to script)
//
// When condition is true, parses the block normally.
// When condition is false, skips tokens until @end without parsing.

ParserResult<StmtNodePtr> AstBuilder::parse_compile_if()
{
   kt::Log log(__FUNCTION__);

   Token compif_token = this->ctx.tokens().current();
   this->ctx.tokens().advance();  // consume @if

   // Expect '('
   if (not this->ctx.tokens().current().is(TokenKind::LeftParen)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, this->ctx.tokens().current(),
         "Expected '(' after @if");
   }
   this->ctx.tokens().advance();  // consume '('

   // Parse condition: identifier '=' value
   Token ident_token = this->ctx.tokens().current();
   if (not ident_token.is(TokenKind::Identifier)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, ident_token, "Expected identifier in @if condition");
   }

   GCstr *ident_str = ident_token.payload().as_string();
   std::string_view condition_name(strdata(ident_str), ident_str->len);
   this->ctx.tokens().advance();  // consume identifier

   // Expect '='
   if (not this->ctx.tokens().current().is(TokenKind::Equals)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, this->ctx.tokens().current(), "Expected '=' in @if condition");
   }
   this->ctx.tokens().advance();  // consume '='

   // Parse the condition value - can be true, false, or a string
   Token value_token = this->ctx.tokens().current();
   bool is_bool_value = false;
   bool bool_value = false;
   std::string_view string_value;

   if (value_token.is(TokenKind::TrueToken)) {
      is_bool_value = true;
      bool_value = true;
   }
   else if (value_token.is(TokenKind::FalseToken)) {
      is_bool_value = true;
      bool_value = false;
   }
   else if (value_token.is(TokenKind::String)) {
      is_bool_value = false;
      GCstr *str = value_token.payload().as_string();
      if (str) string_value = std::string_view(strdata(str), str->len);
   }
   else return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, value_token, "Expected 'true', 'false', or a string literal in @if condition");

   this->ctx.tokens().advance();  // consume value

   // Expect ')'

   if (not this->ctx.tokens().current().is(TokenKind::RightParen)) {
      return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, this->ctx.tokens().current(), "Expected ')' after @if condition");
   }
   this->ctx.tokens().advance();  // consume ')'

   // Evaluate condition

   bool condition_result = false;

   if (condition_name IS "imported") {
      if (not is_bool_value) return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, value_token, "Condition 'imported' requires a boolean value");
      bool is_imported = this->ctx.is_being_imported();
      condition_result = is_imported IS bool_value;
      this->record_conditional_input(tiri::cache::ConditionalKind::IMPORTED, condition_name,
         is_imported ? "true" : "false");
   }
   else if (condition_name IS "debug") {
      if (not is_bool_value) return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, value_token, "Condition 'debug' requires a boolean value");
      const int64_t log_level = GetResource(RES::LOG_LEVEL);
      const bool debug_mode = log_level > 2;
      condition_result = debug_mode IS bool_value;
      this->record_conditional_input(tiri::cache::ConditionalKind::DEBUG_MODE, condition_name,
         debug_mode ? "true" : "false");
      this->record_conditional_input(tiri::cache::ConditionalKind::LOG_LEVEL, condition_name,
         std::to_string(log_level));
   }
   else if (condition_name IS "platform") {
      if (is_bool_value) return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, value_token, "Condition 'platform' requires a string value");
      const SystemState *state = GetSystemState();
      std::string_view current_platform = state->Platform ? state->Platform : "";
      condition_result = kt::iequals(current_platform, string_value);
      this->record_conditional_input(tiri::cache::ConditionalKind::PLATFORM, string_value, current_platform);
   }
   else if (condition_name IS "exists") {
      if (is_bool_value) return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, value_token, "Condition 'exists' requires a string path value");

      if (string_value.starts_with("modules:")) {
         std::string_view module_name = string_value.substr(8);
         condition_result = include_module_name_is_valid(module_name) and this->module_is_available(module_name);
         this->record_module_observation(module_name, condition_result);
      }
      else {

         // Resolve the path relative to the current script
         std::string check_path;
         if (this->ctx.lex().chunk_arg) {
            std::string current_file(this->ctx.lex().chunk_arg);
            if (not current_file.empty() and (current_file[0] IS '@' or current_file[0] IS '=')) {
               current_file = current_file.substr(1);
            }
            size_t last_sep = current_file.find_last_of("/\\");
            if (last_sep != std::string::npos) {
               check_path = current_file.substr(0, last_sep + 1) + std::string(string_value);
            }
            else {
               std::string_view working_path;
               this->ctx.lua().script->getWorkingPath(working_path);
               if (not working_path.empty()) check_path = std::string(working_path) + std::string(string_value);
               else check_path = std::string(string_value);
            }
         }
         else {
            std::string_view working_path;
            this->ctx.lua().script->getWorkingPath(working_path);
            if (not working_path.empty()) check_path = std::string(working_path) + std::string(string_value);
            else check_path = std::string(string_value);
         }

         condition_result = (!AnalysePath(check_path, nullptr));
         if (auto manifest = this->cache_manifest()) {
            manifest->ResolutionInputs.push_back({ std::string(string_value), this->cache_context_path(), check_path });
         }
         this->record_conditional_input(tiri::cache::ConditionalKind::EXISTS, string_value,
            condition_result ? "true" : "false");
      }
   }
   else return this->fail<StmtNodePtr>(ParserErrorCode::UnexpectedToken, ident_token, "Unknown @if condition: " + std::string(condition_name));

   if (condition_result) { // Condition is true - parse statements until @end
      log.detail("@if condition true, parsing block");

      std::vector<StmtNodePtr> statements;

      while (not this->ctx.tokens().current().is(TokenKind::CompileEnd) and
             not this->ctx.tokens().current().is(TokenKind::EndOfFile)) {
         auto stmt = this->parse_statement();
         if (not stmt.ok()) return ParserResult<StmtNodePtr>::failure(stmt.error_ref());
         if (stmt.value_ref()) statements.push_back(std::move(stmt.value_ref()));
         this->append_pending_statements(statements);
      }

      // Expect @end

      if (not this->ctx.tokens().current().is(TokenKind::CompileEnd)) {
         return this->fail<StmtNodePtr>(ParserErrorCode::ExpectedToken, this->ctx.tokens().current(),
            "Expected @end to close @if block");
      }
      this->ctx.tokens().advance();  // consume @end

      // The selected branch is source-level syntax, not a runtime block.  Return its first statement and queue the
      // remainder so bindings (including module namespaces) retain compilation-unit scope.

      if (statements.empty()) return ParserResult<StmtNodePtr>::success(nullptr);
      StmtNodePtr first = std::move(statements.front());
      for (size_t i = 1; i < statements.size(); ++i) {
         this->pending_statements.push_back(std::move(statements[i]));
      }
      return ParserResult<StmtNodePtr>::success(std::move(first));
   }
   else {
      log.detail("@if condition false, skipping to @end");
      this->skip_to_compile_end();
      return ParserResult<StmtNodePtr>::success(nullptr);
   }
}
