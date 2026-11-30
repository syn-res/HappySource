# Guest-side: copy and run the Direct3D 9 probe (no game code).
Copy-Item '\\vboxsvr\HappyWars\work\claude\dyncapture\d3d9_probe.py' 'C:\HW\Claude\' -Force
& C:\HW\python\python.exe -B C:\HW\Claude\d3d9_probe.py 2>&1 | ForEach-Object { "$_" }
