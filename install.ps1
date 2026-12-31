# Installs the latest vex release for Windows x64:
#
#   irm https://raw.githubusercontent.com/cagatay005/vex/main/install.ps1 | iex
#
# The archive is checked against the release's SHA-256 list. vex.exe goes to
# %LOCALAPPDATA%\Programs\vex, which is added to the PATH of the current user; no
# administrator rights are needed. Settings: $env:VEX_INSTALL_DIR changes the directory,
# $env:VEX_NO_PATH = 1 leaves the PATH alone.
& {
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue' # the progress bar slows downloads down a lot
    [Net.ServicePointManager]::SecurityProtocol =
        [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    $base = 'https://github.com/cagatay005/vex/releases/latest/download'
    $dir = if ($env:VEX_INSTALL_DIR) { $env:VEX_INSTALL_DIR } else { Join-Path $env:LOCALAPPDATA 'Programs\vex' }
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('vex-' + [Guid]::NewGuid())
    New-Item -ItemType Directory $tmp | Out-Null
    try {
        $sums = Join-Path $tmp 'SHA256SUMS.txt'
        Invoke-WebRequest -UseBasicParsing "$base/SHA256SUMS.txt" -OutFile $sums
        $line = Get-Content $sums | Where-Object { $_ -match 'windows-x86_64\.zip$' } | Select-Object -First 1
        if (-not $line) { throw 'the release has no Windows build' }
        $hash, $file = $line -split '\s+\*?', 2

        $zip = Join-Path $tmp $file
        Invoke-WebRequest -UseBasicParsing "$base/$file" -OutFile $zip
        if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $hash) {
            throw "the checksum of $file is wrong; nothing was installed"
        }
        Expand-Archive $zip -DestinationPath $tmp
        New-Item -ItemType Directory -Force $dir | Out-Null
        $exe = Join-Path $dir 'vex.exe'
        Copy-Item (Join-Path $tmp ($file -replace '\.zip$', '\vex.exe')) $exe -Force
        Write-Host "Installed $(& $exe --version) to $exe"
    } finally {
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }

    if (-not $env:VEX_NO_PATH) {
        # Read and write the value unexpanded, so entries such as %USERPROFILE%\bin survive.
        $key = Get-Item 'HKCU:\Environment'
        $path = $key.GetValue('Path', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if (($path -split ';') -notcontains $dir) {
            $new = (@($path.TrimEnd(';'), $dir) | Where-Object { $_ }) -join ';'
            Set-ItemProperty 'HKCU:\Environment' Path $new -Type ExpandString
            # Any change made through this method tells running programs to reload PATH.
            [Environment]::SetEnvironmentVariable('VEX_PATH_CHANGED', $null, 'User')
        }
        if (($env:Path -split ';') -notcontains $dir) { $env:Path += ";$dir" }
        $found = (Get-Command vex -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
        if ($found -and $found -ne $exe) {
            Write-Warning "'vex' still starts another copy: $found. Delete that one to use the new version."
        }
    }
}
