using System;
using System.Collections.Generic;
using System.Text.RegularExpressions;
using vxpmsdk.Components;

namespace vxpmsdk.Tests
{
    /// <summary>
    /// Minimal JSON-schema (draft 2020-12 subset) validator over <see cref="PMSDKJson"/> trees: type, const, enum, pattern,
    /// required, properties, additionalProperties, items, min/maxItems, minProperties, minimum, exclusiveMinimum, $ref
    /// into $defs. Enough for rig.schema.json; unknown keywords are ignored. Test-only (no schema library in Unity).
    /// </summary>
    internal static class PMSDKJsonSchemaCheck
    {
        public static List<string> Validate(PMSDKJsonObject schemaRoot, object instance)
        {
            List<string> errors = new List<string>();
            Check(schemaRoot, schemaRoot, instance, "$", errors);
            return errors;
        }

        private static void Check(PMSDKJsonObject root, PMSDKJsonObject schema, object value, string path, List<string> errors)
        {
            string reference = schema["$ref"] as string;
            if (reference != null) {
                Check(root, Resolve(root, reference), value, path, errors);
                return;
            }
            if (schema.Contains("const") && !JsonEquals(schema["const"], value)) {
                errors.Add(path + ": must equal " + schema["const"]);
            }
            List<object> allowed = schema["enum"] as List<object>;
            if (allowed != null) {
                bool found = false;
                foreach (object a in allowed) {
                    found |= JsonEquals(a, value);
                }
                if (!found) {
                    errors.Add(path + ": not one of the enum values (" + value + ")");
                }
            }
            object type = schema["type"];
            if (type != null && !TypeMatches(type, value)) {
                errors.Add(path + ": wrong type (" + Describe(value) + ")");
                return;
            }
            if (value is string) {
                string pattern = schema["pattern"] as string;
                if (pattern != null && !Regex.IsMatch((string)value, pattern)) {
                    errors.Add(path + ": '" + value + "' does not match " + pattern);
                }
            }
            if (value is double) {
                double d = (double)value;
                if (schema["minimum"] is double && d < (double)schema["minimum"]) {
                    errors.Add(path + ": below minimum");
                }
                if (schema["exclusiveMinimum"] is double && d <= (double)schema["exclusiveMinimum"]) {
                    errors.Add(path + ": not above exclusiveMinimum");
                }
            }
            List<object> list = value as List<object>;
            if (list != null) {
                if (schema["minItems"] is double && list.Count < (double)schema["minItems"]) {
                    errors.Add(path + ": fewer than minItems");
                }
                if (schema["maxItems"] is double && list.Count > (double)schema["maxItems"]) {
                    errors.Add(path + ": more than maxItems");
                }
                PMSDKJsonObject items = schema["items"] as PMSDKJsonObject;
                if (items != null) {
                    for (int i = 0; i < list.Count; i++) {
                        Check(root, items, list[i], path + "[" + i + "]", errors);
                    }
                }
            }
            PMSDKJsonObject obj = value as PMSDKJsonObject;
            if (obj != null) {
                List<object> required = schema["required"] as List<object>;
                if (required != null) {
                    foreach (object r in required) {
                        if (!obj.Contains((string)r)) {
                            errors.Add(path + ": missing required '" + r + "'");
                        }
                    }
                }
                if (schema["minProperties"] is double && obj.Keys.Count < (double)schema["minProperties"]) {
                    errors.Add(path + ": fewer than minProperties");
                }
                PMSDKJsonObject props = schema["properties"] as PMSDKJsonObject;
                object additional = schema["additionalProperties"];
                foreach (string key in obj.Keys) {
                    PMSDKJsonObject sub = props != null ? props[key] as PMSDKJsonObject : null;
                    if (sub != null) {
                        Check(root, sub, obj[key], path + "." + key, errors);
                    } else if (additional is bool && !(bool)additional) {
                        errors.Add(path + ": unexpected property '" + key + "'");
                    } else if (additional is PMSDKJsonObject) {
                        Check(root, (PMSDKJsonObject)additional, obj[key], path + "." + key, errors);
                    }
                }
            }
        }

        private static PMSDKJsonObject Resolve(PMSDKJsonObject root, string reference)
        {
            if (!reference.StartsWith("#/")) {
                throw new NotSupportedException(reference);
            }
            object node = root;
            foreach (string part in reference.Substring(2).Split('/')) {
                node = ((PMSDKJsonObject)node)[part];
            }
            return (PMSDKJsonObject)node;
        }

        private static bool TypeMatches(object type, object value)
        {
            List<object> types = type as List<object>;
            if (types != null) {
                foreach (object t in types) {
                    if (TypeMatches(t, value)) {
                        return true;
                    }
                }
                return false;
            }
            switch ((string)type) {
                case "object": return value is PMSDKJsonObject;
                case "array": return value is List<object>;
                case "string": return value is string;
                case "boolean": return value is bool;
                case "null": return value == null;
                case "number": return value is double;
                case "integer": return value is double && Math.Abs((double)value - Math.Round((double)value)) < 1e-12;
                default: return true;
            }
        }

        private static bool JsonEquals(object a, object b)
        {
            return Equals(a, b);
        }

        private static string Describe(object value)
        {
            return value == null ? "null" : value.GetType().Name;
        }
    }
}
