using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Atrium.Settings;

internal sealed record PeripheralInfo(string Id, string Name, int Kind, string Transport, string Provider, int Dpi, bool Writable, int[] Stages);
internal sealed record PeripheralSample(long Stamp, int Flags, int[] Levels, PeripheralInfo[] Devices, int KeyErrors = 0)
{
    internal bool Reading => (Flags & 1) != 0;
    internal bool Paused => (Flags & 2) != 0;
    internal bool HistoryFailed => (Flags & 4) != 0;
    internal static int Percent(int code) => (code & 127) - 1;
    internal static bool Valid(int code) => code == 0 || code is > 0 and <= 229 && Percent(code) is >= 0 and <= 100;

    internal static PeripheralSample? Parse(JsonNode? node)
    {
        try
        {
            if (node is not JsonObject obj || obj["op"]?.GetValue<string>() != "peripherals" ||
                obj["levels"] is not JsonArray levels || obj["devices"] is not JsonArray devices ||
                levels.Count != devices.Count || devices.Count > 16) return null;
            long stamp = obj["stamp"]?.GetValue<long>() ?? -1;
            if (stamp < 0 || stamp > DateTimeOffset.UtcNow.AddDays(1).ToUnixTimeMilliseconds()) return null;
            var infos = new List<PeripheralInfo>();
            var codes = new List<int>();
            for(int i=0; i<devices.Count; ++i)
            {
                if (devices[i] is not JsonObject d) return null;
                int code = levels[i]?.GetValue<int>() ?? -1;
                string id = d["id"]?.GetValue<string>() ?? "";
                string name = d["name"]?.GetValue<string>() ?? "";
                int kind = d["kind"]?.GetValue<int>() ?? -1;
                int dpi = d["dpi"]?.GetValue<int>() ?? 0;
                if (!Valid(code) || kind is <0 or >4 || name.Length is 0 or >64 ||
                    id.Length!=16 || !id.All(Uri.IsHexDigit) || infos.Any(x=>x.Id==id) ||
                    dpi!=0 && (kind!=0 || dpi is <50 or >25600)) return null;
                bool writable = dpi!=0 && d["writable"]?.GetValue<bool>()==true;
                var stages = (d["stages"] as JsonArray ?? []).Select(x=>x?.GetValue<int>()??0)
                    .Where(v=>v is >=50 and <=25600).Distinct().Take(8).ToArray();
                infos.Add(new(id,name,kind,d["transport"]?.GetValue<string>()??"",
                    d["provider"]?.GetValue<string>()??"",dpi,writable,stages));
                codes.Add(code);
            }
            return new(stamp,obj["flags"]?.GetValue<int>()??0,codes.ToArray(),infos.ToArray(),obj["keyErrors"]?.GetValue<int>()??0);
        }
        catch(Exception e) when(e is InvalidOperationException or FormatException or OverflowException) { return null; }
    }
}

internal readonly record struct PeripheralPoint(long Time, int Percent, bool Break, bool Charging = false);

internal sealed class PeripheralArchive
{
    internal static readonly string[] Kinds = ["鼠标", "键盘", "耳机", "手柄", "其他外设"];
    internal static readonly string[] Glyphs = ["\uE962", "\uE765", "\uE7F6", "\uE7FC", "\uE772"];
    internal List<PeripheralPoint>[] Lines { get; } = Enumerable.Range(0,16).Select(_=>new List<PeripheralPoint>()).ToArray();
    internal bool Incomplete { get; private set; }
    private const long Week = 7 * 86400;

    // Old positional CSV and name-only caches cannot prove hardware identity.
    internal static PeripheralArchive Load(string profile, PeripheralInfo[] devices, long now)
    {
        var archive = new PeripheralArchive();
        var gap = Enumerable.Repeat(true, devices.Length).ToArray();
        var keys = devices.Select((d,i)=>(d.Id,i)).ToDictionary(x=>x.Id,x=>x.i);
        for (long day = now / 86400 - 7; day <= now / 86400; day++)
        {
            string file = Path.Combine(profile, "PeripheralHistory", $"devices-{day % 8}.csv");
            if (!File.Exists(file)) continue;
            try
            {
                using var stream = File.Open(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                if (stream.Length > 3 * 1024 * 1024) { archive.Incomplete = true; continue; }
                using var reader = new StreamReader(stream);
                while (reader.ReadLine() is { } row)
                {
                    string[] parts = row.Split(',');
                    if (parts.Length > 17 || !long.TryParse(parts[0], CultureInfo.InvariantCulture, out long time) ||
                        time / 86400 != day || time < now - Week || time > now) continue;
                    for(int i=0;i<devices.Length;i++)
                    {
                        int code=0;
                        for(int j=1;j<parts.Length;j++)
                        {
                            var field=parts[j];
                            if(field.Length>17 && field[16]==':' && keys.TryGetValue(field[..16],out int slot) && slot==i)
                            {
                                int.TryParse(field.AsSpan(17),CultureInfo.InvariantCulture,out code);
                                break;
                            }
                        }
                        if (!PeripheralSample.Valid(code) || code==0) { gap[i]=true; continue; }
                        archive.Lines[i].Add(new(time,PeripheralSample.Percent(code),gap[i],(code&128)!=0));
                        gap[i]=false;
                    }
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { archive.Incomplete = true; }
        }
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
