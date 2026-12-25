#:property AllowUnsafeBlocks=true
#:property PublishAot=false
#:property TargetFramework=net10.0
// Times the detail model's work on this PC's graphics card, with Direct3D 11 timestamps.
//     dotnet run tools/detail/speed.cs
// The weights are made up: they set the picture, not the time. Nothing here is used by the app.
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

unsafe class Speed
{
    [DllImport("d3d11")] static extern int D3D11CreateDevice(nint adapter, int driver, nint software, uint flags, int[] levels, uint count, uint sdk, out nint device, out int level, out nint context);
    [DllImport("d3dcompiler_47")] static extern int D3DCompile(byte[] source, nuint size, nint name, nint defines, nint include, [MarshalAs(UnmanagedType.LPStr)] string entry, [MarshalAs(UnmanagedType.LPStr)] string target, uint flags, uint flags2, out nint code, out nint errors);
    [StructLayout(LayoutKind.Sequential)] struct Tex { public uint W, H, Mips, Slices; public int Format; public uint Samples, Quality; public int Usage; public uint Bind, Cpu, Misc; }
    [StructLayout(LayoutKind.Sequential)] struct Samp { public int Filter, U, V, W; public float Bias; public uint Aniso; public int Cmp; public float B0, B1, B2, B3, Min, Max; }
    struct Image { public nint Srv, Uav; public uint W, H; }
    record Pass(nint Shader, Image In, Image In2, Image Out);

    static nint dev, ctx;
    static void* F(nint o, int i) => (*(void***)o)[i];
    static void Check(int hr, string what) { if (hr < 0) throw new Exception($"{what}: 0x{hr:X8}"); }

    static Image Make(int w, int h, int channels, bool noise = false)
    {
        int slices = (channels + 3) / 4;
        var d = new Tex { W = (uint)w, H = (uint)h, Mips = 1, Slices = (uint)Math.Max(slices, 2), Format = channels == 1 ? 54 : 10, Samples = 1, Bind = 0x88 };
        nint t, s, u;
        Check(((delegate* unmanaged<nint, Tex*, void*, nint*, int>)F(dev, 5))(dev, &d, null, &t), "texture");
        if (noise)
        {
            var r = new Random(1); var px = new Half[w * h];
            for (int i = 0; i < px.Length; i++) px[i] = (Half)r.NextSingle();
            fixed (Half* p = px) ((delegate* unmanaged<nint, nint, uint, void*, void*, uint, uint, void>)F(ctx, 48))(ctx, t, 0, null, p, (uint)w * 2, 0);
        }
        Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 7))(dev, t, null, &s), "srv");
        Check(((delegate* unmanaged<nint, nint, void*, nint*, int>)F(dev, 8))(dev, t, null, &u), "uav");
        return new Image { Srv = s, Uav = u, W = (uint)w, H = (uint)h };
    }

    static nint Compile(string text)
    {
        var b = Encoding.ASCII.GetBytes(text);
        int hr = D3DCompile(b, (nuint)b.Length, 0, 0, 0, "main", "cs_5_0", 1 << 15, 0, out nint code, out nint err);
        string msg = err == 0 ? "" : Marshal.PtrToStringAnsi((nint)((delegate* unmanaged<nint, void*>)F(err, 3))(err))!;
        Check(hr, "shader " + msg);
        void* p = ((delegate* unmanaged<nint, void*>)F(code, 3))(code); nuint n = ((delegate* unmanaged<nint, nuint>)F(code, 4))(code);
        nint sh; Check(((delegate* unmanaged<nint, void*, nuint, nint, nint*, int>)F(dev, 18))(dev, p, n, 0, &sh), "create shader");
        return sh;
    }

    static Random rng = new(7);
    static string Num() => (rng.NextDouble() * 0.2 - 0.1).ToString("F5", CultureInfo.InvariantCulture);
    static string Row(int n) => string.Join(",", Enumerable.Range(0, n).Select(_ => Num()));

    const string Head = "Texture2DArray<float4> src : register(t0); Texture2DArray<float4> more : register(t1); RWTexture2DArray<float4> dst : register(u0); SamplerState clamped : register(s0);\n";

    // One layer. mode: 0 first from one channel, 1 first from two by two pixels, 2 middle, 3 last.
    static string Layer(int mode, int inside, int outside, int w, int h, string real, int start, int outs)
    {
        var s = new StringBuilder(Head);
        int reach = mode == 0 ? 2 : 1, ins = (inside + 3) / 4;
        s.Append($"[numthreads(8,8,1)] void main(uint3 id : SV_DispatchThreadID) {{ float2 uv=(id.xy+0.5)/float2({w},{h});\n");
        for (int o = 0; o < outs; o++) s.Append($"{real}4 o{o}={real}4({Row(4)});\n");
        for (int y = -reach; y <= reach; y++) for (int x = -reach; x <= reach; x++) for (int i = 0; i < ins; i++)
        {
            if (mode == 1) s.Append($"{{ {real}4 v={real}4(src.GatherRed(clamped,float3((id.xy*2+1+2*int2({x},{y}))/float2({w * 2},{h * 2}),0)))-0.5;\n");
            else if (mode == 0) s.Append($"{{ {real} v={real}(src.SampleLevel(clamped,float3(uv,0),0,int2({x},{y})).x)-0.5;\n");
            else s.Append($"{{ {real}4 v={real}4(src.SampleLevel(clamped,float3(uv,{i}),0,int2({x},{y})));\n");
            for (int o = 0; o < outs; o++)
                s.Append(mode == 0 ? $"o{o}+=v*{real}4({Row(4)});\n" : $"o{o}+=mul(v,{real}4x4({Row(16)}));\n");
            s.Append("}\n");
        }
        for (int o = 0; o < outs; o++)
            s.Append(mode == 3 ? $"dst[uint3(id.xy,{start + o})]=o{o};\n"
                : mode == 2 ? $"dst[uint3(id.xy,{start + o})]=max(o{o},0)+src[uint3(id.xy,{start + o})];\n" : $"dst[uint3(id.xy,{start + o})]=max(o{o},0);\n");
        return s.Append('}').ToString();
    }

    // The same layer cut into shaders that each write a few outputs.
    static IEnumerable<Pass> Cut(int mode, int inside, int outside, Image from, Image to, string real, int each)
    {
        for (int o = 0; o < outside / 4; o += each)
            yield return new(Compile(Layer(mode, inside, outside, (int)to.W, (int)to.H, real, o, Math.Min(each, outside / 4 - o))), from, from, to);
    }

    // Every output pixel blends the four curved patches around it, over a plain enlarging.
    static string Blend(int w, int h, int pack) => Head + $@"
[numthreads(8,8,1)] void main(uint3 id : SV_DispatchThreadID) {{
 float2 p=(id.xy+0.5)*float2({w},{h})/float2(1920,1080)-0.5; int2 b=floor(p); float sum=0;
 [unroll] for(int k=0;k<4;k++) {{ int2 c=b+int2(k&1,k>>1); float2 d=p-c; c=clamp(c,0,int2({w - 1},{h - 1}));
  float g=(1-abs(d.x))*(1-abs(d.y)); int s={(pack == 2 ? "((c.x&1)+(c.y&1)*2)*2" : "0")}; int2 q={(pack == 2 ? "c>>1" : "c")};
  float4 a=src[uint3(q,s)], e=src[uint3(q,s+1)];
  sum+=g*(dot(a,float4(1,d.x,d.y,d.x*d.y))+dot(e,float4(d.x*d.x,d.y*d.y,d.x*d.x*d.y,d.x*d.y*d.y))); }}
 dst[uint3(id.xy,0)]=sum+more.SampleLevel(clamped,float3((p+0.5)/float2({w},{h}),0),0).x; }}";

    static double Time(List<Pass> passes, int frames)
    {
        nint Query(int kind) { long d = kind; nint q; Check(((delegate* unmanaged<nint, long*, nint*, int>)F(dev, 24))(dev, &d, &q), "query"); return q; }
        nint dis = Query(3), q0 = Query(2), q1 = Query(2);
        var end = (delegate* unmanaged<nint, nint, void>)F(ctx, 28);
        void Get(nint q, void* data, uint size) { while (((delegate* unmanaged<nint, nint, void*, uint, uint, int>)F(ctx, 29))(ctx, q, data, size, 0) != 0) Thread.SpinWait(50); }
        var ms = new List<double>();
        for (int f = 0; f < frames; f++)
        {
            ((delegate* unmanaged<nint, nint, void>)F(ctx, 27))(ctx, dis); end(ctx, q0);
            foreach (var p in passes)
            {
                nint* srv = stackalloc nint[2] { p.In.Srv, p.In2.Srv }; nint* none = stackalloc nint[2]; nint uav = p.Out.Uav;
                ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 67))(ctx, 0, 2, srv);
                ((delegate* unmanaged<nint, uint, uint, nint*, uint*, void>)F(ctx, 68))(ctx, 0, 1, &uav, null);
                ((delegate* unmanaged<nint, nint, nint*, uint, void>)F(ctx, 69))(ctx, p.Shader, null, 0);
                ((delegate* unmanaged<nint, uint, uint, uint, void>)F(ctx, 41))(ctx, (p.Out.W + 7) / 8, (p.Out.H + 7) / 8, 1);
                ((delegate* unmanaged<nint, uint, uint, nint*, uint*, void>)F(ctx, 68))(ctx, 0, 1, none, null);
                ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 67))(ctx, 0, 2, none);
            }
            end(ctx, q1); end(ctx, dis);
            long* dj = stackalloc long[2]; long a, b; Get(dis, dj, 16); Get(q0, &a, 8); Get(q1, &b, 8);
            if ((int)dj[1] == 0 && f >= frames / 3) ms.Add((b - a) * 1000.0 / dj[0]);
        }
        ms.Sort(); return ms.Count == 0 ? double.NaN : ms[ms.Count / 2];
    }

    static void Main()
    {
        Check(D3D11CreateDevice(0, 1, 0, 0, [0xb000], 1, 7, out dev, out _, out ctx), "device");
        var sd = new Samp { Filter = 0x14, U = 3, V = 3, W = 3, Aniso = 1, Cmp = 1, Max = float.MaxValue };
        nint smp; Check(((delegate* unmanaged<nint, Samp*, nint*, int>)F(dev, 23))(dev, &sd, &smp), "sampler");
        ((delegate* unmanaged<nint, uint, uint, nint*, void>)F(ctx, 70))(ctx, 0, 1, &smp);
        var output = Make(1920, 1080, 1);
        Console.WriteLine("small size    design (channels-layers-pack)   best cut   layers ms   blend ms   total ms");
        foreach (var (w, h) in new[] { (1216, 684), (1384, 778) })
            foreach (var (c, l, pack) in new[] { (8, 1, 1), (8, 2, 1), (8, 4, 1), (16, 2, 1), (12, 2, 2), (16, 2, 2), (16, 4, 2), (24, 2, 2) })
            {
                var small = Make(w, h, 1, true); int pw = w / pack, ph = h / pack;
                Image a = Make(pw, ph, c), b = Make(pw, ph, c), patch = Make(pw, ph, 8 * pack * pack);
                // Which cut is fastest depends on the driver, so every layer kind picks its own.
                List<Pass> Best(int mode, int inside, int outside, Image from, Image to, ref string note)
                {
                    List<Pass> best = []; double low = double.MaxValue;
                    foreach (string real in new[] { "min16float", "float" })
                        foreach (int each in new[] { 1, 2, 4 })
                        {
                            if (each > 1 && each > outside / 4) continue;
                            var p = Cut(mode, inside, outside, from, to, real, each).ToList(); double t = Time(p, 24);
                            if (t < low) { low = t; best = p; Tag = $"{each}{(real == "float" ? "f" : "h")}"; }
                        }
                    note += $" {Tag}:{low:F2}"; return best;
                }
                string note = "";
                var net = Best(pack == 2 ? 1 : 0, pack * pack, c, small, a, ref note);
                var mid = Best(2, c, c, a, b, ref note);
                for (int i = 0; i < l; i++) { foreach (var p in mid) net.Add(p with { In = a, In2 = a, Out = b }); (a, b) = (b, a); }
                net.AddRange(Best(3, c, 8 * pack * pack, a, patch, ref note));
                var tail = new Pass(Compile(Blend(w, h, pack)), patch, small, output);
                double n = Time(net, 120), z = Time([tail], 120), all = Time([.. net, tail], 120);
                Console.WriteLine($"{w,5}x{h,-5} {c,3}-{l}-{pack}  {note,-32} {n,7:F2} {z,7:F2} {all,7:F2}");
            }
    }

    static string Tag = "";
}
