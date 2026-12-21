using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Atrium.Settings;

internal sealed record PeripheralSample(long Stamp, int Flags, int[] Levels, int MouseDpi, int KeyErrors = 0)
{
    internal bool Reading => (Flags & 1) != 0;
    internal bool Paused => (Flags & 2) != 0;
    internal bool HistoryFailed => (Flags & 4) != 0;
    internal static int Percent(int code) => (code & 127) - 1;
    internal static bool Valid(int code) => code == 0 || code is > 0 and <= 229 && Percent(code) is >= 0 and <= 100;

    internal static PeripheralSample? Parse(JsonNode? node)
    {
        if (node is not JsonObject obj || obj["op"] is not JsonValue op || !op.TryGetValue<string>(out var kind)
            || kind != "peripherals" || obj["levels"] is not JsonArray { Count: 4 } values
            || obj["flags"] is not JsonValue flags || !flags.TryGetValue<int>(out var f)
            || obj["stamp"] is not JsonValue stamp || !stamp.TryGetValue<long>(out var t)
            || t < 0 || t > DateTimeOffset.UtcNow.AddDays(1).ToUnixTimeMilliseconds()) return null;
        var levels = new int[4];
        for (int i = 0; i < levels.Length; ++i)
            if (values[i] is not JsonValue v || !v.TryGetValue<int>(out levels[i]) || !Valid(levels[i])) return null;
        int dpi = obj["mouseDpi"] is JsonValue d && d.TryGetValue<int>(out int value)
            && value is >= 50 and <= 25600 ? value : 0;
        return new(t, f, levels, dpi,obj["keyErrors"] is JsonValue k && k.TryGetValue<int>(out var mask)?mask:0);
    }
}

internal readonly record struct PeripheralPoint(long Time, int Percent, bool Break, bool Charging = false);

internal sealed class PeripheralArchive
{
    internal static readonly string[] Names = ["G502 X LIGHTSPEED", "WEIKAV NUT75", "Misiom Alpha Pro", "BIGBIG WON Controller"];
    internal static readonly string[] Kinds = ["鼠标", "键盘", "耳机", "手柄"];
    internal static readonly string[] Glyphs = ["\uE962", "\uE765", "\uE7F6", "\uE7FC"];
    internal List<PeripheralPoint>[] Lines { get; } = [[], [], [], []];
    internal bool Imported { get; private set; }
    internal bool Incomplete { get; private set; }
    private const long Week = 7 * 86400;

    // Import only samples belonging to the four matched models. Never use a
    // cache entry as evidence that a device is currently connected.
    private void ReadLegacy(string directory, long now)
    {
        if (!File.Exists(Path.Combine(directory, "battery-history.json")) ||
            !File.Exists(Path.Combine(directory, "wireless-cache.json"))) return;
        static JsonArray Devices(string path)
        {
            using var stream = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            if (stream.Length > 16 * 1024 * 1024) throw new InvalidDataException();
            return JsonNode.Parse(stream)?["devices"] as JsonArray ?? [];
        }
        var firstLocal = Lines.Select(line => line.Count == 0 ? long.MaxValue : line[0].Time).ToArray();
        var ids = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var entry in Devices(Path.Combine(directory, "wireless-cache.json")).OfType<JsonObject>())
        {
            int index = Array.FindIndex(Names, n => n.Equals(entry["name"]?.ToString(), StringComparison.OrdinalIgnoreCase));
            if (index >= 0 && entry["id"]?.ToString() is { Length: > 0 } id) ids[id] = index;
        }
        foreach (var device in Devices(Path.Combine(directory, "battery-history.json")).OfType<JsonObject>())
        {
            if (!ids.TryGetValue(device["id"]?.ToString() ?? "", out int index) || device["points"] is not JsonArray points) continue;
            foreach (var point in points.OfType<JsonObject>())
            {
                if (point["t"] is not JsonValue t || !t.TryGetValue<long>(out long ms) ||
                    point["c"] is not JsonValue c || !c.TryGetValue<int>(out int percent) || percent is < 0 or > 100) continue;
                long time = ms / 1000;
                if (time < now - Week || time > now || time >= firstLocal[index]) continue;
                Lines[index].Add(new(time, percent, point["isSegmentStart"] is JsonValue b && b.TryGetValue<bool>(out var start) && start));
                Imported = true;
            }
        }
    }

    internal static PeripheralArchive Load(string profile, string legacy, long now)
    {
        var archive = new PeripheralArchive();
        var gap = new bool[] { true, true, true, true };
        for (long day = now / 86400 - 7; day <= now / 86400; day++)
        {
            string file = Path.Combine(profile, "PeripheralHistory", $"day-{day % 8}.csv");
            if (!File.Exists(file)) continue;
            try
            {
                using var stream = File.Open(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                if (stream.Length > 512 * 1024) { archive.Incomplete = true; continue; }
                using var reader = new StreamReader(stream);
                while (reader.ReadLine() is { } row)
                {
                    string[] parts = row.Split(',');
                    if (parts.Length != 5 || !long.TryParse(parts[0], CultureInfo.InvariantCulture, out long time) ||
                        time / 86400 != day || time < now - Week || time > now) continue;
                    for (int i = 0; i < 4; ++i)
                    {
                        if (!int.TryParse(parts[i+1], CultureInfo.InvariantCulture, out int code) ||
                            !PeripheralSample.Valid(code) || code == 0) { gap[i] = true; continue; }
                        archive.Lines[i].Add(new(time, PeripheralSample.Percent(code), gap[i], (code & 128) != 0));
                        gap[i] = false;
                    }
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { archive.Incomplete = true; }
        }
        try { archive.ReadLegacy(legacy, now); }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or JsonException or InvalidOperationException or ArgumentException)
        { archive.Incomplete = true; }
        try {
            var file=Path.Combine(profile,"PeripheralHistory","reset.txt");
            if(File.Exists(file) && new FileInfo(file).Length<=32 && long.TryParse(File.ReadAllText(file),out var cutoff))
                foreach(var line in archive.Lines)line.RemoveAll(p=>p.Time<=cutoff);
        } catch(Exception ex) when(ex is IOException or UnauthorizedAccessException){archive.Incomplete=true;}
        foreach (var line in archive.Lines) line.Sort((a, b) => a.Time.CompareTo(b.Time));
        return archive;
    }

    internal string Statistics(int index)
    {
        var (hours,loss,days)=Consumption(index);
        var charge=Lines[index].LastOrDefault(p=>p.Charging);
        string last=charge.Time>0 ? DateTimeOffset.FromUnixTimeSeconds(charge.Time).LocalDateTime.ToString("MM/dd HH:mm") : "暂无记录";
        string stats=hours<6 || loss<2 ? "有效放电数据积累中" : $"日均耗电 {loss/days:0.#}%   ·   日均记录 {hours/days:0.#} 小时";
        return $"{stats}   ·   上次充电 {last}";
    }
    internal string Estimate(int index, int code, bool continuous=false)
    {
        if (code == 0) return "暂无实时读数";
        if ((code & 128) != 0) return "正在充电";
        int percent = PeripheralSample.Percent(code);
        if (percent == 0) return "请及时充电";
        var (hours,loss,days)=Consumption(index);
        if(hours<6 || loss<2)return "续航数据积累中";
        double remaining = (continuous ? hours : days*24) * percent / loss;
        return remaining < 24 ? $"预计约 {remaining:0.#} 小时" : $"预计约 {remaining/24:0.#} 天";
    }
    private (double Hours,int Loss,double Days) Consumption(int index)
    {
        var line = Lines[index];
        long duration = 0;
        int loss = 0;
        for (int i = 1; i < line.Count; ++i)
        {
            var prev = line[i-1];
            var p = line[i];
            long dt = p.Time - prev.Time;
            if (p.Break || p.Charging || prev.Charging || dt is <= 0 or > 3600 || p.Percent > prev.Percent) continue;
            duration += dt;
            loss += prev.Percent - p.Percent;
        }
        return (duration/3600d,loss,line.Count<2?1:Math.Max(1,(line[^1].Time-line[0].Time)/86400d));
    }
}
