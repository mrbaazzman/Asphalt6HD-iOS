using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("Asphalt 6: Adrenaline HD Setup")]
[assembly: AssemblyDescription("Clean PC setup utility for Asphalt 6: Adrenaline HD Native (iOS v1.1.6)")]
[assembly: AssemblyCompany("Asphalt 6 Native")]
[assembly: AssemblyProduct("Asphalt 6: Adrenaline HD Native")]
[assembly: AssemblyCopyright("MIT Licensed Open Source Runtime")]
[assembly: AssemblyVersion("1.0.0.0")]
[assembly: AssemblyFileVersion("1.0.0.0")]

namespace Asphalt6Installer
{
    [ComImport]
    [Guid("00021401-0000-0000-C000-000000000046")]
    internal class ShellLink
    {
    }

    [ComImport]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("000214F9-0000-0000-C000-000000000046")]
    internal interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszFile, int cchMaxPath, IntPtr pfd, int fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short pwHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, int dwReserved);
        void Resolve(IntPtr hwnd, int fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    internal sealed class InstallJob
    {
        public string IpaPath;
        public string DestDir;
        public bool CreateDesktopShortcut;
    }

    internal sealed class NativeMemoryStream : Stream
    {
        private readonly IntPtr ptr;
        private readonly long length;
        private long pos;

        public NativeMemoryStream(IntPtr ptr, long length)
        {
            this.ptr = ptr;
            this.length = length;
            this.pos = 0;
        }

        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return true; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { return length; } }
        public override long Position
        {
            get { return pos; }
            set { Seek(value, SeekOrigin.Begin); }
        }

        public override void Flush() { }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }

        public override long Seek(long offset, SeekOrigin origin)
        {
            long next;
            if (origin == SeekOrigin.Begin) next = offset;
            else if (origin == SeekOrigin.Current) next = pos + offset;
            else next = length + offset;
            if (next < 0 || next > length) throw new ArgumentOutOfRangeException("offset");
            pos = next;
            return pos;
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            if (pos >= length || count <= 0) return 0;
            long avail = length - pos;
            int n = count < avail ? count : (int)avail;
            Marshal.Copy(new IntPtr(ptr.ToInt64() + pos), buffer, offset, n);
            pos += n;
            return n;
        }
    }

    internal sealed class IpaItem
    {
        public ZipArchiveEntry Entry;
        public string RelPath;
    }

    internal static class InstallerEngine
    {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr FindResourceW(IntPtr hModule, IntPtr lpName, IntPtr lpType);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LoadResource(IntPtr hModule, IntPtr hResInfo);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LockResource(IntPtr hResData);

        [DllImport("kernel32.dll")]
        private static extern uint SizeofResource(IntPtr hModule, IntPtr hResInfo);

        private const string IpaAppPrefix = "Payload/Asphalt6.app/";

        private static Stream OpenRsrcArchiveStream()
        {
            IntPtr hMod = Marshal.GetHINSTANCE(typeof(Program).Module);
            if (hMod == IntPtr.Zero) return null;
            IntPtr hInfo = FindResourceW(hMod, new IntPtr(101), new IntPtr(10));
            if (hInfo == IntPtr.Zero) return null;
            uint sz = SizeofResource(hMod, hInfo);
            if (sz == 0) return null;
            IntPtr hData = LoadResource(hMod, hInfo);
            if (hData == IntPtr.Zero) return null;
            IntPtr p = LockResource(hData);
            if (p == IntPtr.Zero) return null;
            return new NativeMemoryStream(p, sz);
        }

        public static string NormalizeInstallPath(string raw)
        {
            if (string.IsNullOrEmpty(raw)) return string.Empty;
            string s = raw.Trim().Trim('"').Replace('/', '\\');
            while (s.Contains("\\\\")) s = s.Replace("\\\\", "\\");
            s = s.TrimEnd('\\');
            if (s.Length == 0) return string.Empty;
            string tail = Path.GetFileName(s);
            if (string.Equals(tail, "Asphalt 6 HD", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(tail, "Asphalt6HD", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(tail, "Asphalt6", StringComparison.OrdinalIgnoreCase))
            {
                return s;
            }
            return s + "\\Asphalt 6 HD";
        }

        public static string FindDefaultIpa(string baseDir)
        {
            if (string.IsNullOrEmpty(baseDir)) return null;
            try
            {
                string[] exact = {
                    "Asphalt.6.Adrenaline-v1.1.6-most_uniQue.ipa",
                    "Asphalt 6 Adrenaline v1.1.6.ipa",
                    "Asphalt6-v1.1.6.ipa"
                };
                foreach (string name in exact)
                {
                    string p = Path.Combine(baseDir, name);
                    if (File.Exists(p)) return Path.GetFullPath(p);
                }
                string[] files = Directory.GetFiles(baseDir, "*.ipa");
                if (files.Length > 0) return Path.GetFullPath(files[0]);
            }
            catch { }
            return null;
        }

        public static string FindDefaultIpa()
        {
            string found = FindDefaultIpa(Environment.CurrentDirectory);
            if (!string.IsNullOrEmpty(found)) return found;
            try
            {
                string exeDir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
                found = FindDefaultIpa(exeDir);
                if (!string.IsNullOrEmpty(found)) return found;
            }
            catch { }
            return null;
        }

        private static void CopyStreamWithProgress(Stream srcStream, long totalBytes, string dst,
                                                   int basePct, int spanPct, string label,
                                                   ManualResetEventSlim cancelFlag,
                                                   Action<int, string> report)
        {
            byte[] buf = new byte[4 * 1024 * 1024];
            long total = totalBytes > 0 ? totalBytes : 1;
            long copied = 0;

            using (FileStream fsOut = new FileStream(dst, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                int n;
                DateTime lastReport = DateTime.UtcNow;
                while ((n = srcStream.Read(buf, 0, buf.Length)) > 0)
                {
                    if (cancelFlag != null && cancelFlag.IsSet) throw new OperationCanceledException();
                    fsOut.Write(buf, 0, n);
                    copied += n;
                    DateTime now = DateTime.UtcNow;
                    if (report != null && (copied == total || (now - lastReport).TotalMilliseconds >= 75))
                    {
                        lastReport = now;
                        int pct = basePct + (int)((copied * spanPct) / total);
                        report(pct, string.Format("{0} ({1:0.0} / {2:0.0} MB)...",
                               label, copied / (1024.0 * 1024.0), total / (1024.0 * 1024.0)));
                    }
                }
            }
        }

        private static void CopyArchiveEntry(ZipArchive archive, string entryName, string dst,
                                             int basePct, int spanPct, string label,
                                             ManualResetEventSlim cancelFlag,
                                             Action<int, string> report)
        {
            ZipArchiveEntry entry = archive.GetEntry(entryName);
            if (entry == null) throw new FileNotFoundException("Missing entry in embedded payload archive: " + entryName);
            using (Stream zs = entry.Open())
            {
                CopyStreamWithProgress(zs, entry.Length, dst, basePct, spanPct, label, cancelFlag, report);
            }
        }

        private static void ExtractPayloadFromArchive(Stream archiveStream, string finalDir,
                                                      string installedExe, string[] auxFiles,
                                                      ManualResetEventSlim cancelFlag,
                                                      Action<int, string> report)
        {
            using (ZipArchive payloadZip = new ZipArchive(archiveStream, ZipArchiveMode.Read))
            {
                CopyArchiveEntry(payloadZip, "Asphalt6.exe", installedExe,
                                 55, 115, "Installing Asphalt6.exe", cancelFlag, report);
                for (int i = 0; i < auxFiles.Length; i++)
                {
                    CopyArchiveEntry(payloadZip, auxFiles[i],
                                     Path.Combine(finalDir, auxFiles[i]),
                                     170 + i * 15, 15, "Installing " + auxFiles[i], cancelFlag, report);
                }
            }
        }

        private static void CreateShortcut(string lnkPath, string targetExe, string args,
                                           string workDir, string description)
        {
            IShellLinkW link = (IShellLinkW)new ShellLink();
            link.SetPath(targetExe);
            if (!string.IsNullOrEmpty(args)) link.SetArguments(args);
            if (!string.IsNullOrEmpty(workDir)) link.SetWorkingDirectory(workDir);
            if (!string.IsNullOrEmpty(description)) link.SetDescription(description);
            link.SetIconLocation(targetExe, 0);
            IPersistFile pf = (IPersistFile)link;
            pf.Save(lnkPath, true);
        }

        private static string NormalizeZipName(string raw)
        {
            string s = (raw ?? "").Replace('\\', '/');
            while (s.StartsWith("./")) s = s.Substring(2);
            return s.TrimStart('/');
        }

        private static ZipArchiveEntry FindEntry(ZipArchive zip, string wanted)
        {
            string norm = NormalizeZipName(wanted);
            foreach (ZipArchiveEntry e in zip.Entries)
            {
                if (string.Equals(NormalizeZipName(e.FullName), norm, StringComparison.OrdinalIgnoreCase))
                    return e;
            }
            return null;
        }

        private static bool ContainsAscii(byte[] data, string text)
        {
            byte[] pat = Encoding.ASCII.GetBytes(text);
            if (pat.Length == 0 || data == null || data.Length < pat.Length) return false;
            for (int i = 0; i <= data.Length - pat.Length; i++)
            {
                bool ok = true;
                for (int j = 0; j < pat.Length; j++)
                {
                    if (data[i + j] != pat[j]) { ok = false; break; }
                }
                if (ok) return true;
            }
            return false;
        }

        private static byte[] ReadEntryBytes(ZipArchiveEntry entry, int cap)
        {
            using (Stream s = entry.Open())
            using (MemoryStream ms = new MemoryStream())
            {
                byte[] buf = new byte[8192];
                int n;
                while ((n = s.Read(buf, 0, buf.Length)) > 0)
                {
                    ms.Write(buf, 0, n);
                    if (ms.Length > cap) break;
                }
                return ms.ToArray();
            }
        }

        public static string RunInstall(InstallJob job, ManualResetEventSlim cancelFlag,
                                        Action<int, string> report)
        {
            if (report != null) report(15, "Validating IPA archive...");
            if (string.IsNullOrEmpty(job.IpaPath)) throw new ArgumentException("Please select your Asphalt 6: Adrenaline HD v1.1.6 IPA file.");
            if (!File.Exists(job.IpaPath)) throw new FileNotFoundException("Selected IPA file does not exist: " + job.IpaPath);

            long totalIpaBytes = 0;
            ZipArchive ipa;
            try { ipa = ZipFile.OpenRead(job.IpaPath); }
            catch (Exception ex) { throw new InvalidDataException("Selected file is not a valid IPA/ZIP archive: " + ex.Message, ex); }

            using (ipa)
            {
                ZipArchiveEntry info = FindEntry(ipa, IpaAppPrefix + "Info.plist");
                ZipArchiveEntry dataMap = FindEntry(ipa, IpaAppPrefix + "data/file000000.dat");
                ZipArchiveEntry dataFirst = FindEntry(ipa, IpaAppPrefix + "data/file000001.dat");
                ZipArchiveEntry dataMain = FindEntry(ipa, IpaAppPrefix + "data/file00a.bin");
                if (info == null || dataMap == null || dataFirst == null || dataMain == null)
                {
                    throw new InvalidDataException(
                        "Selected IPA does not contain Asphalt 6: Adrenaline HD v1.1.6 game resources " +
                        "(expected Payload/Asphalt6.app/data/*.dat, file00a.bin and Info.plist).");
                }
                byte[] infoBytes = ReadEntryBytes(info, 1024 * 1024);
                if (!ContainsAscii(infoBytes, "1.1.6"))
                {
                    throw new InvalidDataException(
                        "Unsupported Asphalt 6 HD IPA version. This installer requires the v1.1.6 IPA.");
                }
                int count = 0;
                foreach (ZipArchiveEntry e in ipa.Entries)
                {
                    string full = NormalizeZipName(e.FullName);
                    if (!full.StartsWith(IpaAppPrefix, StringComparison.OrdinalIgnoreCase)) continue;
                    if (full.EndsWith("/") || string.IsNullOrEmpty(e.Name)) continue;
                    string rel = full.Substring(IpaAppPrefix.Length);
                    if (rel.Length == 0) continue;
                    count++;
                    totalIpaBytes += e.Length;
                }
                if (count < 4000)
                {
                    throw new InvalidDataException("Selected IPA game resources appear incomplete (found " + count +
                                                   " files under Payload/Asphalt6.app).");
                }
                if (report != null) report(30, string.Format("Validated IPA: {0} game files ({1:0.0} MB)",
                                            count, totalIpaBytes / (1024.0 * 1024.0)));
            }

            Stream rsrcStream = OpenRsrcArchiveStream();
            if (rsrcStream == null)
                throw new DirectoryNotFoundException("This Asphalt6_Installer.exe does not contain its embedded runtime payload.");

            string finalDir = NormalizeInstallPath(job.DestDir);
            if (string.IsNullOrEmpty(finalDir)) throw new ArgumentException("Please specify a valid install folder.");

            string appOutDir = Path.Combine(Path.Combine(finalDir, "Payload"), "Asphalt6.app");
            string udDir = Path.Combine(finalDir, "userdata");
            Directory.CreateDirectory(finalDir);
            Directory.CreateDirectory(appOutDir);
            Directory.CreateDirectory(udDir);

            string installedExe = Path.Combine(finalDir, "Asphalt6.exe");
            string[] auxFiles = { "guest.bin", "libEGL.dll", "libGLESv2.dll", "d3dcompiler_47.dll" };
            try
            {
                using (rsrcStream)
                {
                    ExtractPayloadFromArchive(rsrcStream, finalDir, installedExe, auxFiles, cancelFlag, report);
                }
            }
            catch (IOException ex)
            {
                throw new IOException(
                    "Could not write the installed game files. Close Asphalt6.exe if it is running, then try again. (" +
                    ex.Message + ")", ex);
            }

            if (report != null) report(230, "Extracting game assets from IPA...");
            ZipArchive ipaRead;
            try { ipaRead = ZipFile.OpenRead(job.IpaPath); }
            catch (Exception ex) { throw new InvalidDataException("Unable to reopen selected IPA archive: " + ex.Message, ex); }

            using (ipaRead)
            {
                List<IpaItem> entries = new List<IpaItem>();
                foreach (ZipArchiveEntry e in ipaRead.Entries)
                {
                    string full = NormalizeZipName(e.FullName);
                    if (!full.StartsWith(IpaAppPrefix, StringComparison.OrdinalIgnoreCase)) continue;
                    if (full.EndsWith("/") || string.IsNullOrEmpty(e.Name)) continue;
                    string rel = full.Substring(IpaAppPrefix.Length);
                    if (rel.Length == 0) continue;
                    IpaItem item = new IpaItem();
                    item.Entry = e;
                    item.RelPath = rel;
                    entries.Add(item);
                }

                string fullExtractRoot = Path.GetFullPath(appOutDir) + Path.DirectorySeparatorChar;
                long totalBytes = totalIpaBytes > 0 ? totalIpaBytes : 1;
                long extractedBytes = 0;
                byte[] copyBuf = new byte[1024 * 1024];
                DateTime lastTick = DateTime.UtcNow;

                for (int i = 0; i < entries.Count; i++)
                {
                    if (cancelFlag != null && cancelFlag.IsSet) throw new OperationCanceledException();
                    IpaItem item = entries[i];
                    string relOs = item.RelPath.Replace('/', Path.DirectorySeparatorChar);
                    string outPath = Path.GetFullPath(Path.Combine(appOutDir, relOs));
                    if (!outPath.StartsWith(fullExtractRoot, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Blocked unsafe path in IPA: " + item.Entry.FullName);

                    string parent = Path.GetDirectoryName(outPath);
                    if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);

                    using (Stream zs = item.Entry.Open())
                    using (FileStream fsOut = new FileStream(outPath, FileMode.Create, FileAccess.Write, FileShare.None))
                    {
                        int n;
                        while ((n = zs.Read(copyBuf, 0, copyBuf.Length)) > 0)
                        {
                            if (cancelFlag != null && cancelFlag.IsSet) throw new OperationCanceledException();
                            fsOut.Write(copyBuf, 0, n);
                            extractedBytes += n;
                        }
                    }

                    DateTime now = DateTime.UtcNow;
                    if (report != null && (i + 1 == entries.Count || (now - lastTick).TotalMilliseconds >= 75))
                    {
                        lastTick = now;
                        int pct = 230 + (int)((extractedBytes * 740L) / totalBytes);
                        if (pct > 970) pct = 970;
                        report(pct, string.Format("Extracting game assets ({0}/{1}): {2}",
                               i + 1, entries.Count, item.RelPath));
                    }
                }
            }

            if (report != null) report(980, "Creating shortcuts...");
            if (job.CreateDesktopShortcut)
            {
                string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                if (!string.IsNullOrEmpty(desktop))
                {
                    CreateShortcut(Path.Combine(desktop, "Asphalt 6 HD.lnk"), installedExe, null,
                                   finalDir, "Play Asphalt 6: Adrenaline HD");
                }
            }

            if (report != null) report(1000, "Installation complete!");
            return finalDir;
        }
    }

    internal sealed class InstallerForm : Form
    {
        private TextBox txtIpa;
        private TextBox txtDest;
        private Button btnIpa;
        private Button btnDest;
        private Label lblPreview;
        private CheckBox chkDesktop;
        private ProgressBar progressBar;
        private Label lblStatus;
        private Button btnInstall;
        private Button btnCopyPath;
        private Button btnClose;

        private bool installing;
        private string completedDir;
        private readonly ManualResetEventSlim cancelFlag = new ManualResetEventSlim(false);

        public InstallerForm()
        {
            Text = "Asphalt 6: Adrenaline HD - Installer";
            ClientSize = new Size(620, 344);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            Font = new Font("Segoe UI", 9F, FontStyle.Regular, GraphicsUnit.Point);
            AutoScaleMode = AutoScaleMode.Dpi;
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            Label lblTitle = new Label();
            lblTitle.Text = "Asphalt 6: Adrenaline HD - Native PC Setup";
            lblTitle.Font = new Font("Segoe UI", 13F, FontStyle.Bold, GraphicsUnit.Point);
            lblTitle.Location = new Point(20, 14);
            lblTitle.Size = new Size(580, 28);
            Controls.Add(lblTitle);

            Label lblSub = new Label();
            lblSub.Text = "Select your Asphalt 6: Adrenaline HD v1.1.6 IPA and install folder. No internet required.";
            lblSub.Location = new Point(20, 44);
            lblSub.Size = new Size(580, 20);
            Controls.Add(lblSub);

            txtIpa = AddRow("IPA File (.ipa):", 76, "", out btnIpa);
            Label lblHint = new Label();
            lblHint.Text = "Requires the v1.1.6 IPA. Your IPA is never modified; assets are extracted unmodified.";
            lblHint.ForeColor = SystemColors.GrayText;
            lblHint.Location = new Point(142, 107);
            lblHint.Size = new Size(458, 18);
            Controls.Add(lblHint);

            txtDest = AddRow("Install Folder:", 134, "C:\\Games\\Asphalt 6 HD", out btnDest);
            lblPreview = new Label();
            lblPreview.Location = new Point(142, 162);
            lblPreview.Size = new Size(458, 20);
            lblPreview.AutoEllipsis = true;
            Controls.Add(lblPreview);

            chkDesktop = new CheckBox();
            chkDesktop.Text = "Create Desktop shortcut";
            chkDesktop.Checked = true;
            chkDesktop.Location = new Point(142, 192);
            chkDesktop.Size = new Size(240, 22);
            Controls.Add(chkDesktop);

            progressBar = new ProgressBar();
            progressBar.Location = new Point(20, 228);
            progressBar.Size = new Size(580, 22);
            progressBar.Minimum = 0;
            progressBar.Maximum = 1000;
            Controls.Add(progressBar);

            lblStatus = new Label();
            lblStatus.Text = "Ready. Select your Asphalt 6: Adrenaline HD v1.1.6 IPA and click Install.";
            lblStatus.Location = new Point(20, 258);
            lblStatus.Size = new Size(580, 20);
            lblStatus.AutoEllipsis = true;
            Controls.Add(lblStatus);

            btnCopyPath = new Button();
            btnCopyPath.Text = "Copy Path";
            btnCopyPath.Location = new Point(20, 300);
            btnCopyPath.Size = new Size(106, 30);
            btnCopyPath.Visible = false;
            btnCopyPath.Click += OnCopyPathClick;
            Controls.Add(btnCopyPath);

            btnInstall = new Button();
            btnInstall.Text = "Install";
            btnInstall.Location = new Point(410, 300);
            btnInstall.Size = new Size(92, 30);
            btnInstall.Click += OnInstallClick;
            AcceptButton = btnInstall;
            Controls.Add(btnInstall);

            btnClose = new Button();
            btnClose.Text = "Close";
            btnClose.Location = new Point(508, 300);
            btnClose.Size = new Size(92, 30);
            btnClose.Click += OnCloseClick;
            Controls.Add(btnClose);

            btnIpa.Click += delegate { BrowseIpa(); };
            btnDest.Click += delegate { BrowseDestFolder(); };
            txtDest.TextChanged += delegate { UpdateDestPreview(); };
            FormClosing += OnFormClosing;

            string foundIpa = InstallerEngine.FindDefaultIpa();
            if (!string.IsNullOrEmpty(foundIpa)) txtIpa.Text = foundIpa;
            UpdateDestPreview();
        }

        private TextBox AddRow(string labelText, int y, string defaultVal, out Button btn)
        {
            Label lbl = new Label();
            lbl.Text = labelText;
            lbl.Location = new Point(20, y + 3);
            lbl.Size = new Size(120, 20);
            Controls.Add(lbl);

            TextBox tb = new TextBox();
            tb.Text = defaultVal;
            tb.Location = new Point(142, y);
            tb.Size = new Size(360, 23);
            Controls.Add(tb);

            btn = new Button();
            btn.Text = "Browse...";
            btn.Location = new Point(510, y - 1);
            btn.Size = new Size(90, 25);
            Controls.Add(btn);
            return tb;
        }

        private void BrowseIpa()
        {
            using (OpenFileDialog dlg = new OpenFileDialog())
            {
                dlg.Title = "Select Asphalt 6: Adrenaline HD v1.1.6 IPA File";
                dlg.Filter = "iOS IPA (*.ipa)|*.ipa|All Files (*.*)|*.*";
                string cur = txtIpa.Text.Trim();
                if (!string.IsNullOrEmpty(cur))
                {
                    try
                    {
                        string dir = Path.GetDirectoryName(cur);
                        if (!string.IsNullOrEmpty(dir) && Directory.Exists(dir)) dlg.InitialDirectory = dir;
                    }
                    catch { }
                }
                if (dlg.ShowDialog(this) == DialogResult.OK) txtIpa.Text = dlg.FileName;
            }
        }

        private void BrowseDestFolder()
        {
            using (FolderBrowserDialog dlg = new FolderBrowserDialog())
            {
                dlg.Description = "Select Install Base Folder (Asphalt 6 HD will be added)";
                dlg.ShowNewFolderButton = true;
                string cur = txtDest.Text.Trim();
                if (!string.IsNullOrEmpty(cur) && Directory.Exists(cur)) dlg.SelectedPath = cur;
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    txtDest.Text = InstallerEngine.NormalizeInstallPath(dlg.SelectedPath);
                    UpdateDestPreview();
                }
            }
        }

        private void UpdateDestPreview()
        {
            string norm = InstallerEngine.NormalizeInstallPath(txtDest.Text);
            lblPreview.Text = string.IsNullOrEmpty(norm)
                ? "Final path: (select a folder)"
                : "Final path: " + norm;
        }

        private void SetBusy(bool busy)
        {
            installing = busy;
            Control[] inputs = { txtIpa, btnIpa, txtDest, btnDest, chkDesktop, btnInstall };
            foreach (Control c in inputs) c.Enabled = !busy;
            btnClose.Text = busy ? "Cancel" : "Close";
        }

        private void OnInstallClick(object sender, EventArgs e)
        {
            if (installing) return;
            if (string.IsNullOrWhiteSpace(txtIpa.Text) || string.IsNullOrWhiteSpace(txtDest.Text))
            {
                MessageBox.Show(this, "Please select the IPA file and installation folder.",
                                "Asphalt 6: Adrenaline HD Installer", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            if (!File.Exists(txtIpa.Text.Trim()))
            {
                MessageBox.Show(this, "Selected IPA file does not exist:\n" + txtIpa.Text.Trim(),
                                "Asphalt 6: Adrenaline HD Installer", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            string normalized = InstallerEngine.NormalizeInstallPath(txtDest.Text);
            txtDest.Text = normalized;
            UpdateDestPreview();

            InstallJob job = new InstallJob();
            job.IpaPath = txtIpa.Text.Trim();
            job.DestDir = normalized;
            job.CreateDesktopShortcut = chkDesktop.Checked;

            cancelFlag.Reset();
            btnCopyPath.Visible = false;
            progressBar.Value = 0;
            SetBusy(true);

            Thread t = new Thread(delegate()
            {
                string resultDir = null;
                Exception error = null;
                try
                {
                    resultDir = InstallerEngine.RunInstall(job, cancelFlag, delegate(int pct, string text)
                    {
                        if (IsDisposed) return;
                        try
                        {
                            BeginInvoke((MethodInvoker)delegate
                            {
                                if (pct >= 0 && pct <= 1000) progressBar.Value = pct;
                                lblStatus.Text = text ?? "";
                            });
                        }
                        catch { }
                    });
                }
                catch (Exception ex) { error = ex; }

                if (IsDisposed) return;
                try
                {
                    BeginInvoke((MethodInvoker)delegate
                    {
                        SetBusy(false);
                        if (error == null && !string.IsNullOrEmpty(resultDir))
                        {
                            completedDir = resultDir;
                            btnCopyPath.Visible = true;
                            progressBar.Value = 1000;
                            lblStatus.Text = "Installation complete!";
                            MessageBox.Show(this,
                                string.Format("Asphalt 6: Adrenaline HD installed cleanly to:\n{0}\n\nLaunch Asphalt6.exe from this folder to play.", resultDir),
                                "Installation Complete", MessageBoxButtons.OK, MessageBoxIcon.Information);
                        }
                        else if (error is OperationCanceledException)
                        {
                            progressBar.Value = 0;
                            lblStatus.Text = "Installation cancelled.";
                        }
                        else
                        {
                            progressBar.Value = 0;
                            lblStatus.Text = "Installation failed.";
                            MessageBox.Show(this, error != null ? error.Message : "Unknown error",
                                            "Asphalt 6: Adrenaline HD Setup Error", MessageBoxButtons.OK, MessageBoxIcon.Error);
                        }
                    });
                }
                catch { }
            });
            t.IsBackground = true;
            t.SetApartmentState(ApartmentState.STA);
            t.Start();
        }

        private void OnCopyPathClick(object sender, EventArgs e)
        {
            if (!string.IsNullOrEmpty(completedDir))
            {
                Clipboard.SetText(completedDir);
                lblStatus.Text = "Copied path: " + completedDir;
            }
        }

        private void OnCloseClick(object sender, EventArgs e)
        {
            if (installing)
            {
                cancelFlag.Set();
                lblStatus.Text = "Cancelling...";
            }
            else Close();
        }

        private void OnFormClosing(object sender, FormClosingEventArgs e)
        {
            if (installing)
            {
                cancelFlag.Set();
                e.Cancel = true;
            }
        }
    }

    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            if (args != null && args.Length > 0)
            {
                string ipa = null, dest = null;
                bool desktop = true;
                bool silent = false;
                for (int i = 0; i < args.Length; i++)
                {
                    string a = args[i];
                    if ((a == "--ipa" || a == "--game" || a == "--apk") && i + 1 < args.Length) ipa = args[++i];
                    else if (a.StartsWith("--ipa=")) ipa = a.Substring(6);
                    else if (a.StartsWith("--game=")) ipa = a.Substring(7);
                    else if (a.StartsWith("--apk=")) ipa = a.Substring(6);
                    else if (a == "--dest" && i + 1 < args.Length) dest = args[++i];
                    else if (a == "--install-dir" && i + 1 < args.Length) dest = args[++i];
                    else if (a.StartsWith("--dest=")) dest = a.Substring(7);
                    else if (a.StartsWith("--install-dir=")) dest = a.Substring(14);
                    else if (a == "--no-desktop" || a == "--no-shortcut") desktop = false;
                    else if (a == "--silent" || a == "--prepare") silent = true;
                    else if (a == "--help" || a == "-h") return 0;
                }
                if (!string.IsNullOrEmpty(ipa) && !string.IsNullOrEmpty(dest))
                {
                    try
                    {
                        InstallJob job = new InstallJob();
                        job.IpaPath = ipa;
                        job.DestDir = dest;
                        job.CreateDesktopShortcut = desktop;
                        InstallerEngine.RunInstall(job, null, silent ? null :
                            new Action<int, string>(delegate(int pct, string text)
                            {
                                if (text != null) Console.WriteLine("[{0:000}] {1}", pct, text);
                            }));
                        return 0;
                    }
                    catch (Exception ex)
                    {
                        if (!silent)
                            MessageBox.Show(ex.Message, "Asphalt 6: Adrenaline HD Setup Error",
                                            MessageBoxButtons.OK, MessageBoxIcon.Error);
                        try { Console.Error.WriteLine(ex.Message); } catch { }
                        return 1;
                    }
                }
            }

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new InstallerForm());
            return 0;
        }
    }
}
