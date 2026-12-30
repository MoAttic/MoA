# Checks JSON against the files in schemas/, with the part of JSON Schema draft 7 they use.
# A keyword outside that part is an error, so no rule of a schema goes unchecked.

def schema_keywords: [
  "$schema", "$ref", "title", "description", "definitions", "type", "const", "enum", "required", "properties",
  "additionalProperties", "propertyNames", "items", "additionalItems", "minItems", "maxItems", "uniqueItems",
  "minLength", "pattern", "minimum", "if", "then", "else"
];

# Gives each keyword of a schema that the check below does not know.
def unknown_keywords:
  if type != "object" then empty
  else
    (keys_unsorted[] | select(IN(schema_keywords[]) | not)),
    (
      (.definitions // {} | .[]), (.properties // {} | .[]),
      .additionalProperties, .propertyNames, .additionalItems, .if, .then, .else,
      (.items | if type == "array" then .[] else . end)
      | unknown_keywords
    )
  end;

# A parameter named $type would hide the builtin of that name.
def is($wanted): if $wanted == "integer" then type == "number" and . == floor else type == $wanted end;

# Gives one line for each breach.
def schema_errors($schema; $root; $at):
  . as $value
  | def rule($name): if $schema | has($name) then $schema[$name] else true end;
    if $schema == false then "\($at) is not allowed"
    elif ($schema | type) != "object" then empty
    elif $schema | has("$ref") then
      ($root.definitions[$schema["$ref"] | ltrimstr("#/definitions/")] // error("no schema at \($schema["$ref"])")) as $target
      | schema_errors($target; $root; $at)
    elif ($schema | has("type")) and ([$schema.type] | flatten | all(. as $name | $value | is($name) | not)) then
      "\($at) is not of type \([$schema.type] | flatten | join(" or "))"
    else
      (select(($schema | has("const")) and $value != $schema.const) | "\($at) is not \($schema.const)"),
      (select(($schema | has("enum")) and all($schema.enum[]; . != $value)) | "\($at) is not in \($schema.enum)"),
      (strings | select(length < ($schema.minLength // 0)) | "\($at) is too short"),
      (strings | select($schema.pattern != null) | select(test($schema.pattern) | not) | "\($at) does not match \($schema.pattern)"),
      (numbers | select(. < ($schema.minimum // .)) | "\($at) is under \($schema.minimum)"),
      (arrays | select(length < ($schema.minItems // 0) or length > ($schema.maxItems // length)) | "\($at) has \(length) entries"),
      (arrays | select($schema.uniqueItems and (unique | length) != length) | "\($at) repeats an entry"),
      (
        arrays | range(length) as $i
        | (if $schema.items | type != "array" then rule("items")
           elif $i < ($schema.items | length) then $schema.items[$i]
           else rule("additionalItems") end) as $item
        | .[$i] | schema_errors($item; $root; "\($at)[\($i)]")
      ),
      (objects | $schema.required[]? as $name | select(has($name) | not) | "\($at) has no \($name)"),
      (
        objects | keys_unsorted[] as $name
        | ($name | schema_errors(rule("propertyNames"); $root; "\($at) key \($name)")),
          (
            (if $schema.properties // {} | has($name) then $schema.properties[$name] else rule("additionalProperties") end) as $entry
            | .[$name] | schema_errors($entry; $root; "\($at).\($name)")
          )
      ),
      (
        select($schema | has("if"))
        | (if [schema_errors($schema.if; $root; $at)] == [] then rule("then") else rule("else") end) as $branch
        | schema_errors($branch; $root; $at)
      )
    end;

def schema_errors($schema): schema_errors($schema; $schema; "$");
