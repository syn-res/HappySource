param()
$ErrorActionPreference = 'Stop'
$reviewRoot = $PSScriptRoot
$launcher = Join-Path $reviewRoot 'sources\happy-wars-launcher-main'
$server = Join-Path $reviewRoot 'sources\happy-wars-server-main'
$readerSettings = [Xml.XmlReaderSettings]::new()
$readerSettings.DtdProcessing = [Xml.DtdProcessing]::Prohibit
$readerSettings.XmlResolver = $null
$reader = [Xml.XmlReader]::Create((Join-Path $launcher 'Launcher.Properties.Resources.resx'), $readerSettings)
$xml = [Xml.XmlDocument]::new()
try { $xml.Load($reader) } finally { $reader.Dispose() }
$resources = [ordered]@{}
foreach ($node in $xml.SelectNodes('/root/data')) {
    $name = $node.GetAttribute('name')
    if ($name.StartsWith('k') -and -not $node.HasAttribute('mimetype') -and -not $node.HasAttribute('type')) {
        $resources[$name] = $node.SelectSingleNode('value').InnerText
    }
}
$members = [ordered]@{}
foreach ($file in @('ConfigurationByLauncher.cs', 'DisplayMode.cs', 'KeyConfData.cs', 'OptionInfo.cs')) {
    $source = Get-Content -LiteralPath (Join-Path $launcher "Launcher\$file") -Raw
    $members[$file] = @([regex]::Matches($source, '\[DataMember\(Name = "([^"]+)"\)\]') | ForEach-Object { $_.Groups[1].Value })
}
$keySource = Get-Content -LiteralPath (Join-Path $launcher 'Launcher\KeyConfData.cs') -Raw
$fields = @{}
foreach ($match in [regex]::Matches($keySource, '\[DataMember\(Name = "([^"]+)"\)\]\s+public int (\w+);')) {
    $fields[$match.Groups[2].Value] = $match.Groups[1].Value
}
$assignments = @([regex]::Matches($keySource, '(?m)^\s*(\w+_) = (\d+|\w+_);') | ForEach-Object {
    [ordered]@{ field = $_.Groups[1].Value; json_key = $fields[$_.Groups[1].Value]; value = $_.Groups[2].Value }
})
$controller = Get-Content -LiteralPath (Join-Path $server 'src\interfaces\http\game-api\game-api.controller.ts') -Raw
$match = [regex]::Match($controller, 'this\.useCases = \{([\s\S]*?)\};')
$operations = @([regex]::Matches($match.Groups[1].Value, '(\w+):\s*\w+') | ForEach-Object { $_.Groups[1].Value })
$report = [ordered]@{
    scope = 'Static extraction of supplied source literals; no archived programs/scripts executed'
    launcher_resource_strings = $resources
    launcher_data_members = $members
    launcher_key_assignments_in_source_order = $assignments
    launcher_key_assignment_note = 'First movement block is WASD; else block is French ZQSD. Later assignments are common. Values are virtual/extended key codes, not WinForms mouse-button enums.'
    server_implemented_operations = $operations
    server_package_license = (Get-Content -LiteralPath (Join-Path $server 'package.json') -Raw | ConvertFrom-Json).license
    archive_manifests = 'archive_manifest.json'
    provenance = @(
        'Launcher.Properties.Resources.resx', 'Launcher/KeyConfData.cs', 'Launcher/ConfigurationByLauncher.cs',
        'Launcher/DisplayMode.cs', 'Launcher/OptionInfo.cs', 'src/interfaces/http/game-api/game-api.controller.ts'
    )
}
$report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $reviewRoot 'source_findings.json') -Encoding utf8
[pscustomobject]@{ resource_strings = $resources.Count; key_fields = $fields.Count; operations = $operations; license = $report.server_package_license } | ConvertTo-Json
$resources.GetEnumerator() | Where-Object { $_.Key -match 'Default|Minimum|Maximum|Resolution|Sensitivity|LauncherOption|GameID|GraphicsQuality' } | Format-Table -AutoSize
