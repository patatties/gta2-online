# Extracts an InstallShield 6+ cabinet set (data1.hdr + dataN.cab) to a folder.
# Format as documented by unshield (https://github.com/twogood/unshield, MIT).
# Usage: extract-iscab.ps1 -Header <dir>\data1.hdr -OutDir <dir> [-List]
param(
    [Parameter(Mandatory)][string]$Header,
    [Parameter(Mandatory)][string]$OutDir,
    [switch]$List
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.IO.Compression;
using System.Collections.Generic;
using System.Text;

public static class IsCab {
    static uint U32(byte[] b, long o) { return BitConverter.ToUInt32(b, (int)o); }
    static ushort U16(byte[] b, long o) { return BitConverter.ToUInt16(b, (int)o); }
    static ulong U64(byte[] b, long o) { return BitConverter.ToUInt64(b, (int)o); }
    static string Z(byte[] b, long o) { int e = (int)o; while (b[e] != 0) e++; return Encoding.GetEncoding(1252).GetString(b, (int)o, e - (int)o); }

    public static List<string> Run(string hdrPath, string outDir, bool listOnly) {
        var log = new List<string>();
        byte[] h = File.ReadAllBytes(hdrPath);
        if (U32(h, 0) != 0x28635349) throw new Exception("not an InstallShield cabinet header");
        uint ver = U32(h, 4);
        int major;
        if (ver >> 24 == 1) major = (int)((ver >> 12) & 0xf);
        else major = (int)(ver & 0xffff) / 100;
        if (major < 6) throw new Exception("cabinet version " + major + " not supported (need 6+)");
        long cd = U32(h, 12);
        long fto = U32(h, cd + 0x0c);
        uint dirCount = U32(h, cd + 0x1c);
        uint fileCount = U32(h, cd + 0x28);
        long fto2 = U32(h, cd + 0x2c);
        long ft = cd + fto;
        string dir0 = Path.GetDirectoryName(Path.GetFullPath(hdrPath));
        string prefix = Path.GetFileNameWithoutExtension(hdrPath).TrimEnd('0','1','2','3','4','5','6','7','8','9');
        log.Add(String.Format("cabinet v{0}: {1} dirs, {2} files", major, dirCount, fileCount));
        var buf = new byte[0x10000];
        for (uint i = 0; i < fileCount; i++) {
            long p = ft + fto2 + i * 0x57;
            ushort flags = U16(h, p);
            ulong expanded = U64(h, p + 2);
            ulong compressed = U64(h, p + 10);
            ulong dataOff = U64(h, p + 18);
            uint nameOff = U32(h, p + 0x3a);
            ushort dirIdx = U16(h, p + 0x3e);
            byte linkFlags = h[p + 0x54];
            ushort volume = U16(h, p + 0x55);
            if ((flags & 8) != 0 || dataOff == 0) continue;           // invalid
            if ((linkFlags & 1) != 0) continue;                       // duplicate of an earlier file
            string name = Z(h, ft + nameOff);
            string dir = dirIdx < dirCount ? Z(h, ft + U32(h, ft + dirIdx * 4)) : "";
            string rel = dir.Length > 0 ? dir + "\\" + name : name;
            if (rel.Contains("..") || Path.IsPathRooted(rel)) throw new Exception("unsafe path " + rel);
            log.Add(String.Format("{0,-50} {1,12:N0}  vol {2}  flags {3:X}", rel, expanded, volume, flags));
            if (listOnly) continue;
            if ((flags & 1) != 0) throw new Exception("split file not supported: " + rel);
            if ((flags & 2) != 0) throw new Exception("obfuscated file not supported: " + rel);
            string dest = Path.Combine(outDir, rel);
            Directory.CreateDirectory(Path.GetDirectoryName(dest));
            string cab = Path.Combine(dir0, prefix + volume + ".cab");
            using (var cf = File.OpenRead(cab))
            using (var of = File.Create(dest)) {
                cf.Position = (long)dataOff;
                if ((flags & 4) == 0) {
                    ulong left = expanded;
                    while (left > 0) { int n = cf.Read(buf, 0, (int)Math.Min((ulong)buf.Length, left)); if (n <= 0) throw new Exception("truncated " + rel); of.Write(buf, 0, n); left -= (ulong)n; }
                } else {
                    long left = (long)compressed;
                    var lenb = new byte[2];
                    while (left > 0) {
                        if (cf.Read(lenb, 0, 2) != 2) throw new Exception("truncated " + rel);
                        int clen = BitConverter.ToUInt16(lenb, 0);
                        if (clen == 0) throw new Exception("zero chunk in " + rel);
                        var chunk = new byte[clen];
                        int got = 0; while (got < clen) { int n = cf.Read(chunk, got, clen - got); if (n <= 0) throw new Exception("truncated " + rel); got += n; }
                        using (var ds = new DeflateStream(new MemoryStream(chunk), CompressionMode.Decompress)) {
                            int n; while ((n = ds.Read(buf, 0, buf.Length)) > 0) of.Write(buf, 0, n);
                        }
                        left -= 2 + clen;
                    }
                }
                if ((ulong)of.Length != expanded) throw new Exception(String.Format("size mismatch {0}: {1} != {2}", rel, of.Length, expanded));
            }
        }
        return log;
    }
}
'@

[IsCab]::Run((Resolve-Path $Header).Path, [IO.Path]::GetFullPath($OutDir), [bool]$List)
