# Guest-side: hashes of three launcher-flagged files in the VM project copy (read only).
foreach ($f in 'json\action\player_mage.json', 'effect\effectBresFileList.nut', 'audio\BGM2.xwb') {
  "vm   " + (Get-FileHash -Algorithm SHA256 (Join-Path 'C:\HW\HappyWars\Data' $f)).Hash.ToLower().Substring(0, 16) + " $f" }
