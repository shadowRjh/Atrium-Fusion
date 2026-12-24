using System.Text.Json.Nodes;
using Atrium.Settings;

static void Check(bool pass)
{
    if(!pass) throw new Exception("Unexpected peripheral sample");
}
var sample = JsonNode.Parse("""
{"stamp":0,"flags":0,"op":"peripherals","levels":[1,229],"devices":[
  {"id":"0000000000000001","name":"Mouse","kind":0,"dpi":800,"writable":true,"stages":[400,800]},
  {"id":"0000000000000002","name":"Keyboard","kind":1}]}
""")!;
var parsed = PeripheralSample.Parse(sample)!;
Check(parsed.Devices.Length==2 && parsed.Devices[0].Writable && !parsed.Devices[1].Writable);
Check(PeripheralSample.Percent(parsed.Levels[0])==0 && PeripheralSample.Percent(parsed.Levels[1])==100);
sample["devices"]![1]!["id"]="0000000000000001";
Check(PeripheralSample.Parse(sample)==null);
sample["devices"]=new JsonArray();
Check(PeripheralSample.Parse(sample)==null);
sample["levels"]=new JsonArray();
Check(PeripheralSample.Parse(sample)?.Devices.Length==0);

var dir=Directory.CreateTempSubdirectory("atrium-history-");
var history=dir.CreateSubdirectory("PeripheralHistory");
try
{
    long now=1764000000;
    var file=Path.Combine(history.FullName,$"devices-{now/86400%8}.csv");
    File.WriteAllText(file,$"{now-100},0000000000000001:90,0000000000000002:50\n"+
        $"{now-70},0000000000000002:49\n"+
        $"{now-10},0000000000000002:48,0000000000000001:89\n");
    var archive=PeripheralArchive.Load(dir.FullName,parsed.Devices.Reverse().ToArray(),now);
    Check(!archive.Incomplete && archive.Lines[1].Count==2 && archive.Lines[0].Count==3);
    Check(archive.Lines[1][1].Percent==88 && archive.Lines[1][1].Break && !archive.Lines[0][2].Break);
    var another=PeripheralArchive.Load(dir.FullName,[parsed.Devices[0] with {Id="bbbbbbbbbbbbbbbb"}],now);
    Check(another.Lines[0].Count==0);
    File.Delete(file);
}
finally
{
    history.Delete();
    dir.Delete();
}
Console.WriteLine("Settings IPC, zero battery, device reorder, disconnect, history isolation passed");
