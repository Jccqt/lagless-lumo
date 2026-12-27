#:property AllowUnsafeBlocks=true
#:property PublishAot=false
#:property TargetFramework=net10.0
// Runs the app's own Smooth mode shaders on two pictures, on the processor (WARP), so that
// today.py can be compared with them. The passes follow src/frame_gen.cpp.
//     dotnet run tools/smooth/shaders.cs -- SRC_SHADERS older.rgba newer.rgba middle.rgba WIDTH HEIGHT
//         [models/NAME.txt mix.rgba]     also runs the mixing model (mix.hlsl) and saves its picture and its numbers
//         [models/A.txt models/B.txt ... --time] times ComposePS and every model on this PC's graphics card instead
//         [--runs N]                     how many times each (300)
using System.Globalization;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;

unsafe class Shaders
{
    [DllImport("d3d11")] static extern int D3D11CreateDevice(nint adapter, int driver, nint software, uint flags, int[] levels, uint count, uint sdk, out nint device, out int level, out nint context);
    [DllImport("d3dcompiler_47")] static extern int D3DCompile(byte[] source, nuint size, nint name, nint defines, nint include, [MarshalAs(UnmanagedType.LPStr)] string entry, [MarshalAs(UnmanagedType.LPStr)] string target, uint flags, uint flags2, out nint code, out nint errors);
    [StructLayout(LayoutKind.Sequential)] struct Tex { public uint W, H, Mips, Slices; public int Format; public uint Samples, Quality; public int Usage; public uint Bind, Cpu, Misc; }
    [StructLayout(LayoutKind.Sequential)] struct Data { public void* P; public uint Row, Depth; }
    [StructLayout(LayoutKind.Sequential)] struct Samp { public int Filter, U, V, W; public float Bias; public uint Aniso; public int Cmp; public float B0, B1, B2, B3, Min, Max; }
    [StructLayout(LayoutKind.Sequential)] struct Buf { public uint Size; public int Usage; public uint Bind, Cpu, Misc, Stride; }
    [StructLayout(LayoutKind.Sequential)] struct View { public float X, Y, W, H, Near, Far; }
    record Image(nint T, nint Srv, nint Uav, int W, int H);
    [StructLayout(LayoutKind.Sequential)]
    struct Block { public int SrcW, SrcH, DstW, DstH, GridW, GridH, ParentW, ParentH, Radius, Top; public float Penalty, Half, Tau; public int Style, Precise, Pad; }
    [StructLayout(LayoutKind.Sequential)]
    struct Flow { public int W, H, PatchW, PatchH, CoarseW, CoarseH, Coarsest, Final; }

    const int One = 54, Four = 10, One32 = 41, Two32 = 16, Four32 = 2, Colour = 28;
    static nint dev, ctx, sampler, buffer;
    static readonly Dictionary<string, nint> made = [];
    static byte[] frameGen = [], motion = [], mix = [];
    static void* F(nint o, int i) => (*(void***)o)[i];
    static void Check(int hr, string what) { if (hr < 0) throw new Exception($"{what}: 0x{hr:X8}"); }
    static int Up(int a, int b) => (a + b - 1) / b;

    static Image Make(int w, int h, int format, byte[]? start = null, uint bind = 0x88)
    {
        int size = format switch { One => 2, Four => 8, One32 => 4, Two32 => 8, Four32 => 16, _ => 4 };
        start ??= new byte[w * h * size];
        var d = new Tex { W = (uint)w, H = (uint)h, Mips = 1, Slices = 1, Format = format, Samples = 1, Bind = bind };
        nint t, s, u = 0;
        fixed (byte* p = start)
        {
            var from = new Data { P = p, Row = (uint)(w * size) };
            Check(((delegate* unmanaged<nint, Tex*, Data*, nint*, int>)F(dev, 5))(dev, &d, &from, &t), "texture");
        }
        Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 7))(dev, t, null, &s), "srv");
        if ((bind & 0x80) != 0) Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 8))(dev, t, null, &u), "uav");
        return new(t, s, u, w, h);
    }

    // Several slices of 4 channels.
    static Image Stack(int w, int h, int slices)
    {
        var d = new Tex { W = (uint)w, H = (uint)h, Mips = 1, Slices = (uint)slices, Format = Four, Samples = 1, Bind = 0x88 };
        nint t, s, u;
        Check(((delegate* unmanaged<nint, Tex*, void*, nint*, int>)F(dev, 5))(dev, &d, null, &t), "stack");
        Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 7))(dev, t, null, &s), "srv");
        Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 8))(dev, t, null, &u), "uav");
        return new(t, s, u, w, h);
    }

    static byte[] Read(Image i, int format, int slices, int size)
    {
        var d = new Tex { W = (uint)i.W, H = (uint)i.H, Mips = 1, Slices = (uint)slices, Format = format, Samples = 1, Usage = 3, Cpu = 0x20000 }; nint copy;
        Check(((delegate* unmanaged<nint, Tex*, void*, nint*, int>)F(dev, 5))(dev, &d, null, &copy), "copy");
        ((delegate* unmanaged<nint, nint, nint, void>)F(ctx, 47))(ctx, copy, i.T);
        var bytes = new byte[slices * i.W * i.H * size];
        for (int s = 0; s < slices; s++)
        {
            Data got;
            Check(((delegate* unmanaged<nint, nint, uint, int, uint, Data*, int>)F(ctx, 14))(ctx, copy, (uint)s, 1, 0, &got), "read");
            for (int y = 0; y < i.H; y++) Marshal.Copy((nint)((byte*)got.P + y * got.Row), bytes, (s * i.H + y) * i.W * size, i.W * size);
            ((delegate* unmanaged<nint, nint, uint, void>)F(ctx, 15))(ctx, copy, (uint)s);
        }
        return bytes;
    }

    static nint Draws(Image i)
    {
        nint target; Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 9))(dev, i.T, null, &target), "target"); return target;
    }

    // Draws the whole picture with a pixel shader that reads from t6 on.
    static void Draw(byte[] source, string entry, nint target, int w, int h, Block constants, params Image[] reads)
    {
        Fill(constants);
        nint* views = stackalloc nint[reads.Length], none = stackalloc nint[reads.Length];
        for (int i = 0; i < reads.Length; i++) { views[i] = reads[i].Srv; none[i] = 0; }
        nint cb = buffer, smp = sampler, off = 0; var port = new View { W = w, H = h, Far = 1 };
        ((delegate* unmanaged<nint, uint, nint*, nint, void>)F(ctx, 33))(ctx, 1, &target, 0);
        ((delegate* unmanaged<nint, uint, View*, void>)F(ctx, 44))(ctx, 1, &port);
        ((delegate* unmanaged<nint, int, void>)F(ctx, 24))(ctx, 4);
        ((delegate* unmanaged<nint, nint, nint*, uint, void>)F(ctx, 11))(ctx, Shader(frameGen, "FullscreenVS", "vs_5_0"), null, 0);
        ((delegate* unmanaged<nint, nint, nint*, uint, void>)F(ctx, 9))(ctx, Shader(source, entry, "ps_5_0"), null, 0);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 16))(ctx, 0, 1, &cb);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 10))(ctx, 0, 1, &smp);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 8))(ctx, 6, (uint)reads.Length, views);
        ((delegate* unmanaged<nint, uint, uint, void>)F(ctx, 13))(ctx, 3, 0);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 8))(ctx, 6, (uint)reads.Length, none);
        ((delegate* unmanaged<nint, uint, nint*, nint, void>)F(ctx, 33))(ctx, 1, &off, 0);
    }

    // Reads a model written by astext.py and puts its numbers in the order mix.hlsl reads them.
    static (float[] Numbers, int Channels, bool Aside) Weights(string path)
    {
        var lines = File.ReadAllText(path).Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        using var z = new ZLibStream(new MemoryStream(Convert.FromBase64String(string.Concat(lines[4..^3]))), CompressionMode.Decompress);
        var all = new MemoryStream(); z.CopyTo(all);
        var raw = all.ToArray(); int cut = Array.IndexOf(raw, (byte)10), at = cut + 1;
        var head = JsonDocument.Parse(raw.AsMemory(0, cut)).RootElement; var options = head.GetProperty("options");
        int channels = options.GetProperty("channels").GetInt32(); bool aside = options.TryGetProperty("aside", out var more) && more.GetBoolean();
        if (channels % 4 != 0 || options.GetProperty("layers").GetInt32() != 2 || options.GetProperty("moves").GetBoolean())
            throw new Exception("mix.hlsl is written for two layers, without moves");
        var parts = new Dictionary<string, float[]>();
        foreach (var p in head.GetProperty("shapes").EnumerateObject())
        {
            var v = new float[p.Value.EnumerateArray().Aggregate(1, (n, e) => n * e.GetInt32())];
            for (int i = 0; i < v.Length; i++, at += 2) v[i] = (float)BitConverter.ToHalf(raw, at);
            parts[p.Name] = v;
        }
        var o = new List<float>();
        foreach (var (name, ins, outs) in new[] { ("first", aside ? 13 : 9, channels), ("mid.0", channels, channels), ("mid.1", channels, channels), ("last", channels, aside ? 6 : 4) })
        {
            int room = Up(outs, 4) * 4;  // whole slices, with zeros where the model has no channel
            for (int k = 0; k < room; k++) o.Add(k < outs ? parts[name + ".bias"][k] : 0);
            for (int n = 0; n < 9; n++) for (int i = 0; i < Up(ins, 4) * 4; i++) for (int k = 0; k < room; k++)
                o.Add(i < ins && k < outs ? parts[name + ".weight"][(k * ins + i) * 9 + n] : 0);
        }
        return ([.. o], channels, aside);
    }

    // The middle time of many runs, in milliseconds, from the graphics card's own clock.
    static double Time(Action work, int runs)
    {
        nint Query(int kind) { long d = kind; nint q; Check(((delegate* unmanaged<nint, long*, nint*, int>)F(dev, 24))(dev, &d, &q), "query"); return q; }
        nint clock = Query(3), q0 = Query(2), q1 = Query(2);
        var end = (delegate* unmanaged<nint, nint, void>)F(ctx, 28);
        void Get(nint q, void* data, uint size) { while (((delegate* unmanaged<nint, nint, void*, uint, uint, int>)F(ctx, 29))(ctx, q, data, size, 0) != 0) Thread.SpinWait(50); }
        var ms = new List<double>(); long* rate = stackalloc long[2];
        for (int i = 0; i < runs; i++)
        {
            ((delegate* unmanaged<nint, nint, void>)F(ctx, 27))(ctx, clock); end(ctx, q0); work(); end(ctx, q1); end(ctx, clock);
            long a, b; Get(clock, rate, 16); Get(q0, &a, 8); Get(q1, &b, 8);
            if ((int)rate[1] == 0 && i >= runs / 3) ms.Add((b - a) * 1000.0 / rate[0]);
        }
        ms.Sort(); return ms.Count == 0 ? double.NaN : ms[ms.Count / 2];
    }

    static nint Shader(byte[] source, string entry, string target)
    {
        if (made.TryGetValue(entry, out nint known)) return known;
        int hr = D3DCompile(source, (nuint)source.Length, 0, 0, 0, entry, target, 1 << 15, 0, out nint code, out nint err);
        if (hr < 0) throw new Exception(entry + ": " + (err == 0 ? "" : Marshal.PtrToStringAnsi((nint)((delegate* unmanaged<nint, void*>)F(err, 3))(err))));
        void* p = ((delegate* unmanaged<nint, void*>)F(code, 3))(code); nuint n = ((delegate* unmanaged<nint, nuint>)F(code, 4))(code);
        nint sh; int slot = target[0] == 'c' ? 18 : target[0] == 'v' ? 12 : 15;
        Check(((delegate* unmanaged<nint, void*, nuint, nint, nint*, int>)F(dev, slot))(dev, p, n, 0, &sh), entry);
        return made[entry] = sh;
    }

    static void Fill<T>(T c) where T : unmanaged
    {
        byte* room = stackalloc byte[64]; new Span<byte>(room, 64).Clear(); *(T*)room = c;
        ((delegate* unmanaged<nint, nint, uint, void*, void*, uint, uint, void>)F(ctx, 48))(ctx, buffer, 0, null, room, 0, 0);
    }

    static void Run<T>(byte[] source, string entry, int w, int h, T constants, (int, Image)[] reads, params (int, Image)[] writes) where T : unmanaged
    {
        Fill(constants);
        nint cb = buffer, smp = sampler, none = 0;
        foreach (var (slot, i) in reads) { nint v = i.Srv; ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 67))(ctx, (uint)slot, 1, &v); }
        foreach (var (slot, i) in writes) { nint v = i.Uav; ((delegate* unmanaged<nint, uint, uint, nint*, uint*, void>)F(ctx, 68))(ctx, (uint)slot, 1, &v, null); }
        ((delegate* unmanaged<nint, nint, nint*, uint, void>)F(ctx, 69))(ctx, Shader(source, entry, "cs_5_0"), null, 0);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 70))(ctx, 0, 1, &smp);
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 71))(ctx, 0, 1, &cb);
        ((delegate* unmanaged<nint, uint, uint, uint, void>)F(ctx, 41))(ctx, (uint)Up(w, 8), (uint)Up(h, 8), 1);
        foreach (var (slot, _) in writes) ((delegate* unmanaged<nint, uint, uint, nint*, uint*, void>)F(ctx, 68))(ctx, (uint)slot, 1, &none, null);
        foreach (var (slot, _) in reads) ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 67))(ctx, (uint)slot, 1, &none);
    }

    static void Main(string[] a)
    {
        frameGen = File.ReadAllBytes(Path.Combine(a[0], "frame_gen.hlsl")); motion = File.ReadAllBytes(Path.Combine(a[0], "motion.hlsl"));
        bool time = a.Contains("--time"); a = [.. a.Where(v => v != "--time")];
        int runs = 300, asked = Array.IndexOf(a, "--runs");
        if (asked >= 0) { runs = int.Parse(a[asked + 1]); a = [.. a[..asked], .. a[(asked + 2)..]]; }
        int w = int.Parse(a[4]), h = int.Parse(a[5]);
        Check(D3D11CreateDevice(0, time ? 1 : 5, 0, 0, [0xb000], 1, 7, out dev, out _, out ctx), "device");
        var sd = new Samp { Filter = 0x15, U = 3, V = 3, W = 3, Aniso = 1, Cmp = 1, Max = float.MaxValue }; nint made1;
        Check(((delegate* unmanaged<nint, Samp*, nint*, int>)F(dev, 23))(dev, &sd, &made1), "sampler"); sampler = made1;
        var bd = new Buf { Size = 64, Bind = 4 }; nint made2;
        Check(((delegate* unmanaged<nint, Buf*, void*, nint*, int>)F(dev, 3))(dev, &bd, null, &made2), "buffer"); buffer = made2;

        Image[] rgb = [Make(w, h, Colour, File.ReadAllBytes(a[1]), 8), Make(w, h, Colour, File.ReadAllBytes(a[2]), 8)];
        var half = new Image[2]; var luma = new Image[2, 5];
        for (int s = 0; s < 2; s++)
        {
            half[s] = Make(Up(w, 2), Up(h, 2), One);
            Run(frameGen, "HalfLumaCS", half[s].W, half[s].H, new Block { SrcW = w, SrcH = h, DstW = half[s].W, DstH = half[s].H }, [(0, rgb[s])], (0, half[s]));
            var q = luma[s, 0] = Make(Up(w, 4), Up(h, 4), One);
            Run(frameGen, "LumaQuarterCS", q.W, q.H, new Block { SrcW = w, SrcH = h, DstW = q.W, DstH = q.H }, [(0, rgb[s])], (0, q));
            for (int i = 1; i < 5; i++)
            {
                var from = luma[s, i - 1]; var to = luma[s, i] = Make(Up(from.W, 2), Up(from.H, 2), One);
                Run(frameGen, "HalveCS", to.W, to.H, new Block { SrcW = from.W, SrcH = from.H, DstW = to.W, DstH = to.H }, [(1, from)], (0, to));
            }
        }

        Image? parent = null;
        for (int i = 2; i >= 0; i--)
        {
            Image p = luma[0, i], c = luma[1, i], field = Make(Up(p.W, 4), Up(p.H, 4), Four), spare = Make(field.W, field.H, Four);
            var up = parent ?? field;
            var k = new Block { SrcW = p.W, SrcH = p.H, GridW = field.W, GridH = field.H, ParentW = up.W, ParentH = up.H, Radius = i == 2 ? 8 : 2, Top = i == 2 ? 1 : 0, Penalty = 0.25f, Half = i == 0 ? 1 : 0 };
            Run(frameGen, "SearchCS", field.W, field.H, k, parent == null ? [(2, p), (3, c)] : [(2, p), (3, c), (4, parent)], (1, field));
            Run(frameGen, "PropagateCS", field.W, field.H, k, [(2, p), (3, c), (5, field)], (1, spare));
            Run(frameGen, "PropagateCS", field.W, field.H, k, [(2, p), (3, c), (5, spare)], (1, field));
            parent = field;
        }
        var guess = Make(parent!.W, parent.H, Four);
        Run(frameGen, "MedianCS", guess.W, guess.H, new Block { GridW = guess.W, GridH = guess.H }, [(5, parent)], (1, guess));

        Image[] cost = [Make(half[0].W, half[0].H, Four), Make(half[0].W, half[0].H, Four), Make(half[0].W, half[0].H, Four)];
        Run(frameGen, "CostCS", half[0].W, half[0].H, new Block { SrcW = half[0].W, SrcH = half[0].H, GridW = guess.W, GridH = guess.H }, [(2, half[0]), (3, half[1]), (8, guess)], (5, cost[0]), (6, cost[1]), (7, cost[2]));
        Image marks = Make(luma[0, 0].W, luma[0, 0].H, One), more = Make(marks.W, marks.H, One), share = Make(1, 1, One32);
        var m = new Block { SrcW = half[0].W, SrcH = half[0].H, DstW = marks.W, DstH = marks.H };
        Run(frameGen, "MarkCS", marks.W, marks.H, m, [(14, cost[2])], (2, marks));
        Run(frameGen, "ConfidenceCS", 1, 1, m, [(9, marks)], (4, share));
        Run(frameGen, "SpreadMaxCS", marks.W, marks.H, m, [(9, marks)], (2, more));
        Run(frameGen, "SpreadBlurCS", marks.W, marks.H, m, [(9, more)], (2, marks));

        var flows = new Image[2];
        for (int dir = 0; dir < 2; dir++)
        {
            Image? coarse = null;
            for (int l = 4; l >= 0; l--)
            {
                Image from = luma[dir, l], to = luma[1 - dir, l];
                if (Math.Min(from.W, from.H) < 16) continue;
                int pw = Up(from.W - 8, 4) + 1, ph = Up(from.H - 8, 4) + 1;
                Image[] patch = [Make(pw, ph, Four32), Make(pw, ph, Four32), Make(pw, ph, Four32)];
                var k = new Flow { W = from.W, H = from.H, PatchW = pw, PatchH = ph, CoarseW = coarse?.W ?? 0, CoarseH = coarse?.H ?? 0, Coarsest = coarse == null ? 1 : 0 };
                Run(motion, "PatchStartCS", pw, ph, k, coarse == null ? [(0, from), (1, to)] : [(0, from), (1, to), (4, coarse)], (0, patch[0]), (1, patch[2]));
                int at = 0;
                for (int round = 0; round < 2; round++)
                    for (int pass = 0; pass < 3; pass++)
                    {
                        k.Final = pass == 2 && round == 1 ? 1 : 0;
                        Run(motion, pass == 2 ? "PatchRefineCS" : "PatchSpreadCS", pw, ph, k, [(0, from), (1, to), (2, patch[at]), (3, patch[2])], (0, patch[1 - at]));
                        at = 1 - at;
                    }
                var dense = Make(from.W, from.H, Two32);
                Run(motion, "DensifyCS", from.W, from.H, k, [(0, from), (1, to), (2, patch[at])], (2, dense));
                coarse = dense;
            }
            flows[dir] = coarse!;
        }
        Image older = luma[0, 0], newer = luma[1, 0], check = Make(older.W, older.H, Four32), trust = Make(older.W, older.H, One32), known = Make(older.W, older.H, Four32);
        var f = new Flow { W = older.W, H = older.H };
        Run(motion, "CheckCS", older.W, older.H, f, [(0, older), (1, newer), (5, flows[0]), (6, flows[1])], (3, check));
        Run(motion, "TrustCS", older.W, older.H, f, [(7, check)], (4, trust));
        Run(motion, "MotionCS", older.W, older.H, f, [(7, check), (8, trust)], (5, known));

        var still = Make(w, h, One32); var middle = Make(w, h, Colour, null, 0x28); nint target = Draws(middle);
        var last = new Block { SrcW = w, SrcH = h, DstW = marks.W, DstH = marks.H, GridW = guess.W, GridH = guess.H, Tau = 32, Style = 0, Precise = 1 };
        Image[] seen = [rgb[0], rgb[1], guess, marks, share, still, cost[0], cost[1], cost[2], known];
        void Compose() => Draw(frameGen, "ComposePS", target, w, h, last, seen);
        Compose();
        if (!time) File.WriteAllBytes(a[3], Read(middle, Colour, 1, 4));
        Console.WriteLine("The app's shaders made the middle picture.");
        if (a.Length < (time ? 7 : 8)) return;
        void Say(string name, double ms) => Console.WriteLine(string.Create(CultureInfo.InvariantCulture, $"{name,-34}{ms,7:F2} ms"));
        double plain = 0;
        if (time) { Time(Compose, runs); Say("ComposePS, as in the app", plain = Time(Compose, runs)); }
        foreach (string model in time ? a[6..] : a[6..7])
        {
            var (numbers, channels, aside) = Weights(model); nint weights;
            foreach (string old in made.Keys.Where(k => k.StartsWith("Mix")).ToArray()) made.Remove(old);
            mix = [.. Encoding.ASCII.GetBytes($"#define MIX_S {channels / 4}\n#define MIX_ASIDE {(aside ? 1 : 0)}\n"), .. frameGen, .. File.ReadAllBytes(Path.Combine(AppContext.GetData("EntryPointFileDirectoryPath") as string ?? "tools/smooth", "mix.hlsl"))];
            var wd = new Buf { Size = (uint)numbers.Length * 4, Bind = 4 };
            fixed (float* p = numbers)
            {
                var from = new Data { P = p };
                Check(((delegate* unmanaged<nint, Buf*, Data*, nint*, int>)F(dev, 3))(dev, &wd, &from, &weights), "weights");
            }
            ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 71))(ctx, 1, 1, &weights);
            int sw = marks.W, sh = marks.H;
            Image blend = Make(w, h, Colour), clues = Stack(sw, sh, aside ? 4 : 3), one = Stack(sw, sh, channels / 4), two = Stack(sw, sh, channels / 4);
            Image shares = Make(sw, sh, Four), sharesMore = Make(sw, sh, Four), side = Make(sw, sh, Four32);
            void Side() { if (aside) Run(mix, "MixSideCS", sw, sh, last, [(15, known)], (4, side)); }
            void Clues() => Run(mix, "MixCluesCS", w, h, last, [(2, older), (6, rgb[0]), (7, rgb[1]), (8, guess), (9, marks), (12, cost[0]), (13, cost[1]), (14, cost[2]), (15, known), (19, side)], (0, blend), (1, clues));
            void Network()
            {
                Run(mix, "MixFirstCS", sw, sh, last, [(18, clues)], (1, one));
                Run(mix, "MixMid0CS", sw, sh, last, [(18, one)], (1, two));
                Run(mix, "MixMid1CS", sw, sh, last, [(18, two)], (1, one));
                Run(mix, "MixLastCS", sw, sh, last, [(18, one)], (2, shares), (3, sharesMore));
            }
            void Mixed() => Draw(mix, "MixPS", target, w, h, last, [.. seen, blend, shares, sharesMore, side]);
            void All() { Side(); Clues(); Network(); Mixed(); }
            All();
            if (time)
            {
                Console.WriteLine($"\n{Path.GetFileNameWithoutExtension(model)}");
                if (aside) Say("  the other side's motion", Time(Side, runs));
                Say("  blend and clues", Time(Clues, runs)); Say("  network", Time(Network, runs)); Say("  mixing", Time(Mixed, runs));
                double all = Time(All, runs); Say("  all of it", all); Say("  more than the app needs today", all - plain);
                continue;
            }
            File.WriteAllBytes(a[7], Read(middle, Colour, 1, 4));
            File.WriteAllBytes(Path.ChangeExtension(a[7], ".clues"), Read(clues, Four, aside ? 4 : 3, 8));
            File.WriteAllBytes(Path.ChangeExtension(a[7], ".shares"), aside ? [.. Read(shares, Four, 1, 8), .. Read(sharesMore, Four, 1, 8)] : Read(shares, Four, 1, 8));
            Console.WriteLine("The model's shaders made theirs.");
        }
        if (time) { Console.WriteLine(); Say("ComposePS again", Time(Compose, runs)); }
    }
}
