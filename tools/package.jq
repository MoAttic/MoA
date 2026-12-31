# Checks one example package. The input is {schemas, manifest, table, tokens, cases}, where the
# schemas stand by title and the tokens and cases by the name of their script. The second version of
# a script stands in name.next.moa and belongs to the Reload case of name.
include "schema";

# True when a JSON value can stand for a type of the host table.
def fits($wanted; $structs):
  . as $value
  | if $structs | has($wanted) then
      type == "object"
      and keys_unsorted == [$structs[$wanted][][0]]
      and all($structs[$wanted][]; . as [$field, $kind] | $value[$field] | fits($kind; $structs))
    elif $wanted == "bool" then type == "boolean"
    elif $wanted == "str" then type == "string"
    elif $wanted | IN("f32", "f64") then type == "number"
    elif type != "number" or . != floor then false
    elif $wanted == "Entity" then . > 0
    else
      ($wanted[1:] | tonumber) as $bits
      | if $wanted[0:1] == "u" then . >= 0 and . < pow(2; $bits)
        else . >= -pow(2; $bits - 1) and . < pow(2; $bits - 1) end
    end;

# True when a list of values fits a list of parameters.
def takes($params; $structs):
  length == ($params | length)
  and ([., ($params | map(.[1]))] | transpose | all(. as [$value, $type] | $value | fits($type; $structs)));

# The module path of each `use` line.
def used_modules:
  . as $list
  | range(length) as $i | select($list[$i] | .kind == "Word" and .text == "use")
  | [label $done | $list[$i + 1:][] | if .kind == "NL" or .text == "as" then break $done else .text end] | add;

def declared_entities:
  . as $list
  | range(length - 2) as $i
  | select($list[$i].text == "entity" and $list[$i + 1].kind == "Ident" and $list[$i + 2].text == "{")
  | $list[$i + 1].text;

def package_errors:
  . as {$schemas, $manifest, $table, $tokens, $cases}
  |
  def named($name; $title): schema_errors($schemas[$title]) | "\($name): \(.)";
  def functions: [
    .modules[] | .name as $module | (.structs | map({(.name): .fields}) | add // {}) as $structs
    | .functions[] | {key: "\($module)::\(.name)", value: (. + {structs: $structs})}
  ] | from_entries;
  def events: [.modules[].events[]];
  def call_errors($kind; $functions; $name):
    if $functions[$name] == null then "\($name) is not in the host table"
    elif $functions[$name].kind != $kind then "\($name) is no \($kind)"
    else empty end;
  ($table | functions) as $functions
  | ($table | events) as $events
  | ([$table.modules[] | .name as $module | .events[] | {key: .name, value: $module}] | from_entries) as $owners
  | ($manifest | named("moa.json"; "moa.package/1")),
    ($table | named("moa.capabilities.json"; "moa.capabilities/1")),
    ($events | group_by(.name)[] | select(length > 1) | "two modules declare the event \(.[0].name)"),
    ($manifest.requests - [$table.modules[] | "\(.name)@\(.version)"] | .[] | "the host does not offer \(.)"),
    (
      ($manifest.requests | map(sub("@.*"; "")) | sort) as $asked
      | ([$tokens[] | used_modules] | unique) as $used
      | select($asked != $used) | "the manifest asks for \($asked) and the scripts use \($used)"
    ),
    (
      ([$cases | to_entries[] | .key, (select(.value.kind == "Reload") | "\(.key).next")] | sort) as $wanted
      | select(($tokens | keys) != $wanted) | "the scripts are \($tokens | keys) and the cases \($wanted)"
    ),
    (
      $cases | to_entries[] | .key as $name | .value as $case
      | ([$tokens[$name] | used_modules]) as $uses
      | (
          ($case | named("case"; "moa.case/1")),
          ($case.entity | select(IN($tokens[$name] | declared_entities) | not) | "the script has no entity \(.)"),
          (
            $case.queries // {} | to_entries[] | . as {key: $query, value: $answer}
            | call_errors("Query"; $functions; $query)
              // ($functions[$query] as $function
                  | select($answer | fits($function.returns; $function.structs) | not)
                  | "\($query) does not answer a \($function.returns)")
          ),
          (
            $case.events // [] | .[]
            | (.event as $event | [$events[] | select(.name == $event)][0]) as $event
            | (
                if $event == null then "the host has no event \(.event)"
                elif $owners[$event.name] | IN($uses[]) | not then "the script does not use the module of \($event.name)"
                elif .args | takes($event.params; {}) | not then "\(.event) has other parameters"
                else empty end
              ),
              (
                .commands[] | .[0] as $command | .[1:] as $values
                | call_errors("Command"; $functions; $command)
                  // ($functions[$command] as $function
                      | select($values | takes($function.params; $function.structs) | not)
                      | "\($command) has other parameters")
              )
          )
        )
      | "\($name): \(.)"
    );
