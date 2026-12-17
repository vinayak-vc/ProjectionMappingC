using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace vxpmsdk.Components
{
    /// <summary>
    /// Ordered JSON object for <see cref="PMSDKJson"/>. Values are: PMSDKJsonObject, List&lt;object&gt;, double, string, bool, null.
    /// </summary>
    public sealed class PMSDKJsonObject
    {
        public readonly List<string> Keys = new List<string>();
        private readonly Dictionary<string, object> values = new Dictionary<string, object>();

        public object this[string key]
        {
            get
            {
                object v;
                return values.TryGetValue(key, out v) ? v : null;
            }
            set
            {
                if (!values.ContainsKey(key)) {
                    Keys.Add(key);
                }
                values[key] = value;
            }
        }

        public bool Contains(string key)
        {
            return values.ContainsKey(key);
        }
    }

    /// <summary>
    /// Minimal JSON writer / parser (UnityEngine.JsonUtility cannot do nested numeric arrays such as the 4x4 matrices of
    /// the rig profile, and the package has no JSON dependency). Doubles are written with the round-trip format, so a
    /// write / parse cycle reproduces every number bit for bit.
    /// </summary>
    public static class PMSDKJson
    {
        public static string Serialize(object value, bool pretty)
        {
            StringBuilder sb = new StringBuilder();
            Write(sb, value, pretty, 0);
            return sb.ToString();
        }

        private static void Write(StringBuilder sb, object value, bool pretty, int depth)
        {
            if (value == null) {
                sb.Append("null");
            } else if (value is bool) {
                sb.Append((bool)value ? "true" : "false");
            } else if (value is string) {
                WriteString(sb, (string)value);
            } else if (value is double || value is float || value is int || value is long) {
                double d = Convert.ToDouble(value, CultureInfo.InvariantCulture);
                if (double.IsNaN(d) || double.IsInfinity(d)) {
                    sb.Append("null");
                } else {
                    sb.Append(d.ToString("R", CultureInfo.InvariantCulture));
                }
            } else if (value is PMSDKJsonObject) {
                PMSDKJsonObject o = (PMSDKJsonObject)value;
                if (o.Keys.Count == 0) {
                    sb.Append("{}");
                    return;
                }
                sb.Append('{');
                for (int i = 0; i < o.Keys.Count; i++) {
                    if (i > 0) {
                        sb.Append(',');
                    }
                    NewLine(sb, pretty, depth + 1);
                    WriteString(sb, o.Keys[i]);
                    sb.Append(pretty ? ": " : ":");
                    Write(sb, o[o.Keys[i]], pretty, depth + 1);
                }
                NewLine(sb, pretty, depth);
                sb.Append('}');
            } else if (value is List<object>) {
                List<object> list = (List<object>)value;
                if (list.Count == 0) {
                    sb.Append("[]");
                    return;
                }
                // Short numeric arrays (a matrix row) stay on one line.
                bool flat = true;
                foreach (object item in list) {
                    if (item != null && !(item is double) && !(item is string)) {
                        flat = false;
                    }
                }
                sb.Append('[');
                for (int i = 0; i < list.Count; i++) {
                    if (i > 0) {
                        sb.Append(pretty && flat ? ", " : ",");
                    }
                    if (!flat) {
                        NewLine(sb, pretty, depth + 1);
                    }
                    Write(sb, list[i], pretty, depth + 1);
                }
                if (!flat) {
                    NewLine(sb, pretty, depth);
                }
                sb.Append(']');
            } else {
                throw new ArgumentException("Unsupported JSON value type " + value.GetType().Name);
            }
        }

        private static void NewLine(StringBuilder sb, bool pretty, int depth)
        {
            if (!pretty) {
                return;
            }
            sb.Append('\n');
            sb.Append(' ', depth * 2);
        }

        private static void WriteString(StringBuilder sb, string s)
        {
            sb.Append('"');
            foreach (char c in s) {
                switch (c) {
                    case '"': sb.Append("\\\""); break;
                    case '\\': sb.Append("\\\\"); break;
                    case '\n': sb.Append("\\n"); break;
                    case '\r': sb.Append("\\r"); break;
                    case '\t': sb.Append("\\t"); break;
                    default:
                        if (c < 0x20) {
                            sb.Append("\\u").Append(((int)c).ToString("x4"));
                        } else {
                            sb.Append(c);
                        }
                        break;
                }
            }
            sb.Append('"');
        }

        /// <summary>Parses JSON text; throws FormatException on malformed input.</summary>
        public static object Parse(string text)
        {
            int pos = 0;
            object v = ParseValue(text, ref pos);
            SkipWhite(text, ref pos);
            if (pos != text.Length) {
                throw new FormatException("Unexpected data after the JSON value at " + pos);
            }
            return v;
        }

        private static void SkipWhite(string s, ref int pos)
        {
            while (pos < s.Length && char.IsWhiteSpace(s[pos])) {
                pos++;
            }
            // tolerate a UTF-8 BOM read as U+FEFF
            while (pos < s.Length && s[pos] == '﻿') {
                pos++;
            }
        }

        private static object ParseValue(string s, ref int pos)
        {
            SkipWhite(s, ref pos);
            if (pos >= s.Length) {
                throw new FormatException("Unexpected end of JSON");
            }
            char c = s[pos];
            if (c == '{') {
                pos++;
                PMSDKJsonObject o = new PMSDKJsonObject();
                SkipWhite(s, ref pos);
                if (pos < s.Length && s[pos] == '}') {
                    pos++;
                    return o;
                }
                while (true) {
                    SkipWhite(s, ref pos);
                    string key = ParseString(s, ref pos);
                    SkipWhite(s, ref pos);
                    Expect(s, ref pos, ':');
                    o[key] = ParseValue(s, ref pos);
                    SkipWhite(s, ref pos);
                    if (pos < s.Length && s[pos] == ',') {
                        pos++;
                        continue;
                    }
                    Expect(s, ref pos, '}');
                    return o;
                }
            }
            if (c == '[') {
                pos++;
                List<object> list = new List<object>();
                SkipWhite(s, ref pos);
                if (pos < s.Length && s[pos] == ']') {
                    pos++;
                    return list;
                }
                while (true) {
                    list.Add(ParseValue(s, ref pos));
                    SkipWhite(s, ref pos);
                    if (pos < s.Length && s[pos] == ',') {
                        pos++;
                        continue;
                    }
                    Expect(s, ref pos, ']');
                    return list;
                }
            }
            if (c == '"') {
                return ParseString(s, ref pos);
            }
            if (string.CompareOrdinal(s, pos, "true", 0, 4) == 0) {
                pos += 4;
                return true;
            }
            if (string.CompareOrdinal(s, pos, "false", 0, 5) == 0) {
                pos += 5;
                return false;
            }
            if (string.CompareOrdinal(s, pos, "null", 0, 4) == 0) {
                pos += 4;
                return null;
            }
            int start = pos;
            while (pos < s.Length && "+-0123456789.eE".IndexOf(s[pos]) >= 0) {
                pos++;
            }
            double d;
            if (pos == start || !double.TryParse(s.Substring(start, pos - start), NumberStyles.Float, CultureInfo.InvariantCulture, out d)) {
                throw new FormatException("Bad JSON value at " + start);
            }
            return d;
        }

        private static void Expect(string s, ref int pos, char c)
        {
            if (pos >= s.Length || s[pos] != c) {
                throw new FormatException("Expected '" + c + "' at " + pos);
            }
            pos++;
        }

        private static string ParseString(string s, ref int pos)
        {
            Expect(s, ref pos, '"');
            StringBuilder sb = new StringBuilder();
            while (pos < s.Length) {
                char c = s[pos++];
                if (c == '"') {
                    return sb.ToString();
                }
                if (c != '\\') {
                    sb.Append(c);
                    continue;
                }
                if (pos >= s.Length) {
                    break;
                }
                char e = s[pos++];
                switch (e) {
                    case 'n': sb.Append('\n'); break;
                    case 'r': sb.Append('\r'); break;
                    case 't': sb.Append('\t'); break;
                    case 'b': sb.Append('\b'); break;
                    case 'f': sb.Append('\f'); break;
                    case 'u':
                        sb.Append((char)Convert.ToInt32(s.Substring(pos, 4), 16));
                        pos += 4;
                        break;
                    default: sb.Append(e); break;
                }
            }
            throw new FormatException("Unterminated JSON string");
        }
    }
}
