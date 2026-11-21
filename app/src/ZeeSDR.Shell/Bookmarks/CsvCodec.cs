// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>
/// Bookmark CSV (P12). A header row is required; columns are case-insensitive: <c>name</c> (required), one of
/// <c>frequency_hz</c>, <c>frequency_khz</c>, <c>frequency_mhz</c> or <c>frequency</c> (typed text such as
/// <c>100.3M</c>), and optional <c>mode</c>, <c>bandwidth_hz</c>/<c>bandwidth_khz</c>, <c>list</c>, <c>notes</c>.
/// The delimiter is a comma, or a semicolon when the header has more semicolons than commas. RFC 4180 quotes.
/// Export guards cells against spreadsheet formulas with a leading <c>'</c>, which import strips again.
/// </summary>
public static class CsvCodec
{
    private const string Header = "name,frequency_mhz,mode,bandwidth_hz,list,notes";

    private enum FreqKind
    {
        Hz,
        KHz,
        MHz,
        Text,
    }

    public static BookmarkImport Parse(string text, string fallbackListName)
    {
        ArgumentNullException.ThrowIfNull(text);
        string s = text.Length > 0 && text[0] == '﻿' ? text[1..] : text;
        int lineEnd = s.IndexOfAny(['\r', '\n']);
        string first = lineEnd < 0 ? s : s[..lineEnd];
        char delim = first.Count(c => c == ';') > first.Count(c => c == ',') ? ';' : ',';

        int pos = 0;
        List<string>? header = ReadRecord(s, ref pos, delim);
        if (header is null)
        {
            throw new BookmarkFileException(NoHeader);
        }

        int name = -1, freq = -1, mode = -1, bw = -1, list = -1, notes = -1;
        FreqKind fk = FreqKind.Hz;
        decimal bwScale = 1;
        for (int i = 0; i < header.Count; i++)
        {
            switch (header[i].Trim().ToLowerInvariant())
            {
                case "name": name = name < 0 ? i : name; break;
                case "frequency_hz": SetFreq(i, FreqKind.Hz); break;
                case "frequency_khz": SetFreq(i, FreqKind.KHz); break;
                case "frequency_mhz": SetFreq(i, FreqKind.MHz); break;
                case "frequency": SetFreq(i, FreqKind.Text); break;
                case "mode": mode = mode < 0 ? i : mode; break;
                case "bandwidth_hz" when bw < 0: bw = i; bwScale = 1m; break;
                case "bandwidth_khz" when bw < 0: bw = i; bwScale = 1e3m; break;
                case "list": list = list < 0 ? i : list; break;
                case "notes": notes = notes < 0 ? i : notes; break;
                default: break;
            }
        }

        if (name < 0 || freq < 0)
        {
            throw new BookmarkFileException(NoHeader);
        }

        var b = new ListBuilder(fallbackListName);
        int row = 0;
        while (ReadRecord(s, ref pos, delim) is { } rec)
        {
            row++;
            if (rec.All(string.IsNullOrWhiteSpace))
            {
                row--;
                continue;
            }

            string Cell(int i) => i >= 0 && i < rec.Count ? Unguard(rec[i]) : "";
            if (!TryFrequency(Cell(freq), fk, out double hz))
            {
                b.Skipped++;
                continue;
            }

            double? bandwidth = bw >= 0 && TryNumber(Cell(bw), out decimal w) && w < 1e13m ? (double)(w * bwScale) : null;
            string listCell = Cell(list);
            string? listName = b.OpenList(string.IsNullOrWhiteSpace(listCell) ? null : listCell, true, null);
            if (listName is null)
            {
                b.Skipped++;
                continue;
            }

            if (!b.Add(listName, Cell(name), hz, bandwidth, Cell(mode), Cell(notes), row) && b.Full)
            {
                break;
            }
        }

        return b.Build();

        void SetFreq(int i, FreqKind k)
        {
            if (freq < 0)
            {
                freq = i;
                fk = k;
            }
        }
    }

    public static string Write(IReadOnlyList<BookmarkList> lists)
    {
        var sb = new StringBuilder("﻿").Append(Header).Append("\r\n");
        foreach (BookmarkList l in lists)
        {
            foreach (Bookmark bm in l.Bookmarks)
            {
                sb.Append(Guard(bm.Name)).Append(',')
                  .Append((bm.FrequencyHz / 1e6).ToString("F6", CultureInfo.InvariantCulture)).Append(',')
                  .Append(Guard(bm.Mode ?? "")).Append(',')
                  .Append(bm.BandwidthHz is { } w ? w.ToString("R", CultureInfo.InvariantCulture) : "").Append(',')
                  .Append(Guard(l.Name)).Append(',')
                  .Append(Guard(bm.Notes ?? "")).Append("\r\n");
            }
        }

        return sb.ToString();
    }

    private static string NoHeader =>
        "This CSV file needs a header row with a \"name\" column and a frequency column (frequency_mhz, frequency_khz, frequency_hz or frequency).";

    private static bool Dangerous(char c) => c is '=' or '+' or '-' or '@' or '\t' or '\r';

    /// <summary>
    /// A cell as written: a leading <c>'</c> before text that starts with any number of <c>'</c> and then a formula start
    /// (<c>^'*[=+-@\t\r]</c>), so import, which strips one, gives the same text back (M9: lossless for <c>''=x</c> too);
    /// then RFC 4180 quoting when needed.
    /// </summary>
    private static string Guard(string s)
    {
        bool guarded = QuotesThenFormula(s, 0);
        string v = guarded ? "'" + s : s;
        return v.AsSpan().IndexOfAny(",\"\r\n;") >= 0 ? "\"" + v.Replace("\"", "\"\"", StringComparison.Ordinal) + "\"" : v;
    }

    /// <summary>
    /// Strips one formula guard: a <c>'</c> before any number of <c>'</c> and then <c>= + - @</c>, tab or CR
    /// (<c>^'+[=+-@\t\r]</c>, the guard <see cref="Guard"/> adds).
    /// </summary>
    private static string Unguard(string s) => s.Length >= 2 && s[0] == '\'' && QuotesThenFormula(s, 1) ? s[1..] : s;

    /// <summary>True when <paramref name="s"/> from <paramref name="from"/> is any number of <c>'</c> and then a formula start.</summary>
    private static bool QuotesThenFormula(string s, int from)
    {
        int i = from;
        while (i < s.Length && s[i] == '\'')
        {
            i++;
        }

        return i < s.Length && Dangerous(s[i]);
    }

    private static bool TryFrequency(string cell, FreqKind kind, out double hz)
    {
        hz = 0;
        if (kind == FreqKind.Text)
        {
            return FrequencyText.TryParse(cell.Trim(), out hz);
        }

        if (!TryNumber(cell, out decimal v) || v > 1e13m)
        {
            return false;
        }

        hz = (double)(kind switch
        {
            FreqKind.KHz => v * 1e3m,
            FreqKind.MHz => v * 1e6m,
            _ => v,
        });
        return true;
    }

    /// <summary>
    /// A plain non-negative number. When both <c>.</c> and <c>,</c> appear, the last one is the decimal separator and the
    /// other groups thousands (<c>1,234.5</c>, <c>1.234,5</c>). With only one kind, a single one is the decimal separator
    /// (<c>99,5</c>, <c>99.5</c>) and several group thousands (<c>7,100,000</c>).
    /// </summary>
    private static bool TryNumber(string cell, out decimal value)
    {
        value = 0;
        string t = cell.Trim().Replace(" ", "", StringComparison.Ordinal).Replace(" ", "", StringComparison.Ordinal);
        if (t.Length == 0 || t.Length > 32)
        {
            return false;
        }

        int lastDot = t.LastIndexOf('.'), lastComma = t.LastIndexOf(',');
        char? decimalSep = (lastDot >= 0, lastComma >= 0) switch
        {
            (true, true) => lastDot > lastComma ? '.' : ',',
            (true, false) => t.Count(c => c == '.') == 1 ? '.' : null,
            (false, true) => t.Count(c => c == ',') == 1 ? ',' : null,
            _ => null,
        };
        var sb = new StringBuilder(t.Length);
        for (int i = 0; i < t.Length; i++)
        {
            char c = t[i];
            if (c is not ('.' or ','))
            {
                sb.Append(c);
            }
            else if (decimalSep == c && i == (c == '.' ? lastDot : lastComma))
            {
                sb.Append('.'); // the decimal separator; any other is a thousands separator, dropped
            }
        }

        return decimal.TryParse(sb.ToString(), NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out value);
    }

    /// <summary>Reads one RFC 4180 record from <paramref name="pos"/>; null at the end of the text.</summary>
    private static List<string>? ReadRecord(string s, ref int pos, char delim)
    {
        if (pos >= s.Length)
        {
            return null;
        }

        var fields = new List<string>();
        var cell = new StringBuilder();
        bool quoted = false;
        while (pos < s.Length)
        {
            char c = s[pos++];
            if (quoted)
            {
                if (c == '"')
                {
                    if (pos < s.Length && s[pos] == '"')
                    {
                        cell.Append('"');
                        pos++;
                    }
                    else
                    {
                        quoted = false;
                    }
                }
                else
                {
                    cell.Append(c);
                }

                continue;
            }

            if (c == '"' && cell.Length == 0)
            {
                quoted = true;
            }
            else if (c == delim)
            {
                fields.Add(cell.ToString());
                cell.Clear();
            }
            else if (c is '\r' or '\n')
            {
                if (c == '\r' && pos < s.Length && s[pos] == '\n')
                {
                    pos++;
                }

                break;
            }
            else
            {
                cell.Append(c);
            }
        }

        fields.Add(cell.ToString());
        return fields;
    }
}
