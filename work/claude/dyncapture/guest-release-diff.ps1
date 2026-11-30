# Guest-side: diff the Rally Point release Data (test copy after REPAIR) against the reference Data (VM copy of the
# project's original Data). Read only; below-normal priority. Output: one line per difference, then counts.
[System.Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'BelowNormal'
$ref = 'C:\HW\HappyWars\Data'
$rel = 'C:\HW\Claude\live\20261129T111701\Data'
function Get-Tree($root) {
    $t = @{}
    Get-ChildItem -LiteralPath $root -Recurse -File | ForEach-Object { $t[$_.FullName.Substring($root.Length + 1).Replace('\', '/')] = $_ }
    $t
}
$a = Get-Tree $ref; $b = Get-Tree $rel
$sha = [Security.Cryptography.SHA256]::Create()
function Get-Sha($f) { $s = [IO.File]::OpenRead($f.FullName); try { ([BitConverter]::ToString($sha.ComputeHash($s)) -replace '-', '').ToLower() } finally { $s.Close() } }
$changed = 0; $added = 0; $removed = 0
foreach ($k in ($b.Keys | Sort-Object)) {
    if (-not $a.ContainsKey($k)) { $added++; "ADDED`t$k`t$($b[$k].Length)`t$(Get-Sha $b[$k])"; continue }
    if ($a[$k].Length -ne $b[$k].Length -or (Get-Sha $a[$k]) -ne (Get-Sha $b[$k])) {
        $changed++; "CHANGED`t$k`t$($a[$k].Length)->$($b[$k].Length)`t$(Get-Sha $a[$k])->$(Get-Sha $b[$k])"
    }
}
foreach ($k in ($a.Keys | Sort-Object)) { if (-not $b.ContainsKey($k)) { $removed++; "REMOVED`t$k" } }
"COUNTS changed=$changed added=$added removed=$removed reference=$($a.Count) release=$($b.Count)"
