param([string]$Png, [string]$Ico)
$data = [IO.File]::ReadAllBytes($Png)
$header = [byte[]](0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 1, 0, 32, 0) + [BitConverter]::GetBytes([uint32]$data.Length) + [BitConverter]::GetBytes([uint32]22)
[IO.File]::WriteAllBytes($Ico, [byte[]]($header + $data))
