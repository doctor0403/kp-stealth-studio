# Turtle Beach Stealth Ultra (LBX1482) - Zero-Dependency USB ISP Recovery Script
# Recovers a boot-looping controller from T4 IPRM USB ISP mode (VID 0x2E2C, PID 0x6026)
# into LDRM Update mode (VID 0x10F5, PID 0x7074, "Stealth Ultra Controller Update").

$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot

Write-Host "=================================================================" -ForegroundColor Cyan
Write-Host "  TURTLE BEACH STEALTH ULTRA (LBX1482) - USB ISP RECOVERY TOOL" -ForegroundColor Cyan
Write-Host "=================================================================" -ForegroundColor Cyan
Write-Host ""

$Source = @"
using System;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public class StealthRecoveryHID {
    [DllImport("hid.dll", SetLastError = true)]
    public static extern void HidD_GetHidGuid(out Guid HidGuid);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Auto)]
    public static extern IntPtr SetupDiGetClassDevs(ref Guid ClassGuid, IntPtr Enumerator, IntPtr hwndParent, uint Flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiEnumDeviceInterfaces(IntPtr DeviceInfoSet, IntPtr DeviceInfoData, ref Guid InterfaceClassGuid, uint MemberIndex, ref SP_DEVICE_INTERFACE_DATA DeviceInterfaceData);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Auto)]
    public static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr DeviceInfoSet, ref SP_DEVICE_INTERFACE_DATA DeviceInterfaceData, IntPtr DeviceInterfaceDetailData, uint DeviceInterfaceDetailDataSize, ref uint RequiredSize, IntPtr DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Auto)]
    public static extern SafeFileHandle CreateFile(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);

    [DllImport("hid.dll", SetLastError = true)]
    public static extern bool HidD_GetAttributes(SafeFileHandle HidDeviceObject, ref HIDD_ATTRIBUTES Attributes);

    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVICE_INTERFACE_DATA {
        public uint cbSize;
        public Guid InterfaceClassGuid;
        public uint Flags;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct HIDD_ATTRIBUTES {
        public uint Size;
        public ushort VendorID;
        public ushort ProductID;
        public ushort VersionNumber;
    }

    public static string FindDevicePath(ushort vid, ushort pid) {
        Guid hidGuid;
        HidD_GetHidGuid(out hidGuid);
        IntPtr devInfo = SetupDiGetClassDevs(ref hidGuid, IntPtr.Zero, IntPtr.Zero, 0x12);
        if (devInfo == (IntPtr)(-1)) return null;

        SP_DEVICE_INTERFACE_DATA ifData = new SP_DEVICE_INTERFACE_DATA();
        ifData.cbSize = (uint)Marshal.SizeOf(ifData);

        for (uint i = 0; SetupDiEnumDeviceInterfaces(devInfo, IntPtr.Zero, ref hidGuid, i, ref ifData); i++) {
            uint reqSize = 0;
            SetupDiGetDeviceInterfaceDetail(devInfo, ref ifData, IntPtr.Zero, 0, ref reqSize, IntPtr.Zero);
            if (reqSize == 0) continue;

            IntPtr detailBuf = Marshal.AllocHGlobal((int)reqSize);
            Marshal.WriteInt32(detailBuf, IntPtr.Size == 8 ? 8 : 4 + Marshal.SystemDefaultCharSize);

            if (SetupDiGetDeviceInterfaceDetail(devInfo, ref ifData, detailBuf, reqSize, ref reqSize, IntPtr.Zero)) {
                IntPtr pDevicePath = new IntPtr(detailBuf.ToInt64() + 4);
                string path = Marshal.PtrToStringAuto(pDevicePath);

                SafeFileHandle handle = CreateFile(path, 0, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
                if (!handle.IsInvalid) {
                    HIDD_ATTRIBUTES attr = new HIDD_ATTRIBUTES();
                    attr.Size = (uint)Marshal.SizeOf(attr);
                    if (HidD_GetAttributes(handle, ref attr)) {
                        if (attr.VendorID == vid && attr.ProductID == pid) {
                            handle.Close();
                            Marshal.FreeHGlobal(detailBuf);
                            SetupDiDestroyDeviceInfoList(devInfo);
                            return path;
                        }
                    }
                    handle.Close();
                }
            }
            Marshal.FreeHGlobal(detailBuf);
        }
        SetupDiDestroyDeviceInfoList(devInfo);
        return null;
    }

    public static SafeFileHandle OpenDeviceRW(string path) {
        return CreateFile(path, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
    }
}
"@

Add-Type -TypeDefinition $Source -Language CSharp

# 1. Check if already in LDRM Update Mode (10F5:7074)
$ldrmPath = [StealthRecoveryHID]::FindDevicePath(0x10F5, 0x7074)
if ($ldrmPath) {
    Write-Host "[+] Controller is ALREADY in Update Mode (VID 10F5, PID 7074)!" -ForegroundColor Green
    Write-Host "[*] Run serve_cfw.ps1 with the FIXED LBX1482.wkfw, then open Control Center 2 to recover." -ForegroundColor Cyan
    exit 0
}

# 2. Look for T4 IPRM USB ISP device (2E2C:5826 or 2E2C:6026)
Write-Host "[1] Looking for Bootloader USB ISP mode (VID: 2E2C, PID: 5826 / 6026)..." -ForegroundColor Yellow
$ispPath = [StealthRecoveryHID]::FindDevicePath(0x2E2C, 0x5826)
if (-not $ispPath) { $ispPath = [StealthRecoveryHID]::FindDevicePath(0x2E2C, 0x6026) }

if (-not $ispPath) {
    Write-Host "[-] USB ISP device (2E2C:5826) not detected yet." -ForegroundColor Red
    Write-Host ""
    Write-Host "How to enter USB ISP Recovery Mode:" -ForegroundColor White
    Write-Host "  1. Unplug the USB-C cable from the controller." -ForegroundColor Gray
    Write-Host "  2. Hold down BOTH thumbsticks (click L3 + R3 in and keep holding)." -ForegroundColor Yellow
    Write-Host "  3. While holding L3 + R3, plug the USB-C cable into your PC." -ForegroundColor Yellow
    Write-Host "  4. If using a VM (VMware/Parallels), attach the USB device (DASHINE USB ISP, VID 2E2C / PID 5826) to Windows." -ForegroundColor Yellow
    Write-Host ""
    Write-Host "[*] Waiting up to 30 seconds for 2E2C:5826 / 2E2C:6026..." -ForegroundColor Cyan
    for ($i = 0; $i -lt 30; $i++) {
        $ispPath = [StealthRecoveryHID]::FindDevicePath(0x2E2C, 0x5826)
        if (-not $ispPath) { $ispPath = [StealthRecoveryHID]::FindDevicePath(0x2E2C, 0x6026) }
        if ($ispPath) { break }
        $ldrmPath = [StealthRecoveryHID]::FindDevicePath(0x10F5, 0x7074)
        if ($ldrmPath) { break }
        Start-Sleep -Seconds 1
        Write-Host -NoNewline "."
    }
    Write-Host ""
}

if ($ldrmPath) {
    Write-Host "[+] Controller entered Update Mode (VID 10F5, PID 7074)!" -ForegroundColor Green
    exit 0
}

if (-not $ispPath) {
    Write-Host "[-] Timed out waiting for USB ISP device (2E2C:6026)." -ForegroundColor Red
    exit 1
}

Write-Host "[+] Found USB ISP Bootloader: $ispPath" -ForegroundColor Green

$handle = [StealthRecoveryHID]::OpenDeviceRW($ispPath)
if ($handle.IsInvalid) {
    $err = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
    Write-Error "Failed to open HID device (Win32 error $err). Try running PowerShell as Administrator."
    exit 1
}

$stream = New-Object System.IO.FileStream($handle, [System.IO.FileAccess]::ReadWrite)
try {
    # Packet 1: CMD_CONNECT (0x000000AE LE at payload[0..3], packno=0 at payload[4..7])
    $pktConnect = New-Object byte[] 65
    $pktConnect[0] = 0x00
    $pktConnect[1] = 0xAE
    Write-Host "[2] Sending CMD_CONNECT (0xAE)..." -ForegroundColor Cyan
    $stream.Write($pktConnect, 0, 65)

    # Non-blocking read attempt (300 ms timeout) so we never hang if HID IN isn't queued
    try {
        $rxBuf = New-Object byte[] 65
        $ar = $stream.BeginRead($rxBuf, 0, 65, $null, $null)
        if ($ar.AsyncWaitHandle.WaitOne(300)) {
            $n = $stream.EndRead($ar)
            Write-Host "    Reply ($n B): $([BitConverter]::ToString($rxBuf, 0, [Math]::Min($n, 16)))" -ForegroundColor DarkGray
        }
    } catch { }

    Start-Sleep -Milliseconds 100

    # Packet 2: CMD_RUN_LDROM (0x000000AC LE at payload[0..3], packno=1 at payload[4..7])
    $pktLdrm = New-Object byte[] 65
    $pktLdrm[0] = 0x00
    $pktLdrm[1] = 0xAC
    $pktLdrm[5] = 0x01
    Write-Host "[3] Sending CMD_RUN_LDROM (0xAC) to jump into LDRM Update Mode..." -ForegroundColor Cyan
    $stream.Write($pktLdrm, 0, 65)
} finally {
    $stream.Close()
    $handle.Close()
}

Write-Host "[4] Waiting for Stealth Ultra Controller Update (VID 10F5, PID 7074)..." -ForegroundColor Yellow
$ldrmPath = $null
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    $ldrmPath = [StealthRecoveryHID]::FindDevicePath(0x10F5, 0x7074)
    if ($ldrmPath) { break }
    Write-Host -NoNewline "."
}
Write-Host ""

if ($ldrmPath) {
    Write-Host "[SUCCESS] Controller is now in Update Mode (VID 10F5, PID 7074)!" -ForegroundColor Green
    Write-Host "Next steps:" -ForegroundColor White
    Write-Host "  1. Start serve_cfw.ps1 with the FIXED LBX1482.wkfw (or LBX1482_stock_v1.1.4.wkfw)." -ForegroundColor Cyan
    Write-Host "  2. Launch Turtle Beach Control Center 2 and let it recover/flash firmware." -ForegroundColor Cyan
} else {
    Write-Host "[!] Command sent, but PID 7074 not seen yet." -ForegroundColor Yellow
    Write-Host "    If using a VM, check your VM USB menu and pass through 'Stealth Ultra Controller Update' (VID 10F5, PID 7074) to Windows." -ForegroundColor Yellow
}
