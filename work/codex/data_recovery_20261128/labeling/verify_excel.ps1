$ErrorActionPreference = 'Stop'
$workbookPath = Join-Path $PSScriptRoot 'labels.xlsx'
$qaPath = Join-Path $PSScriptRoot 'workbook_qa'
$excel = New-Object -ComObject Excel.Application
$book = $null
try {
    $excel.Visible = $false
    $excel.DisplayAlerts = $false
    $excel.AskToUpdateLinks = $false
    $book = $excel.Workbooks.Open($workbookPath, 0, $false)
    $excel.CalculateFullRebuild()
    $summary = $book.Worksheets.Item('Summary')
    if ($summary.Range('B5').Value2 -ne 10175 -or $summary.Range('B6').Value2 -ne 16854) {
        throw 'Native Excel summary counts differ from the catalog.'
    }
    $labels = $book.Worksheets.Item('Labels')
    $labels.Range('B2').Value2 = 'QA label'
    $labels.Range('D2').Value2 = 'reviewed'
    $excel.CalculateFullRebuild()
    if ($summary.Range('B7').Value2 -ne 1 -or $summary.Range('B10').Value2 -ne 1) {
        throw 'Native Excel formulas did not respond to a label edit.'
    }
    $labels.Range('B2').ClearContents()
    $labels.Range('D2').Value2 = 'unreviewed'
    $excel.CalculateFullRebuild()
    if ($summary.Range('B7').Value2 -ne 0 -or $summary.Range('B8').Value2 -ne 10175) {
        throw 'Native Excel temporary edits were not restored.'
    }
    $book.Save()
    foreach ($item in @(
        @('Summary', 'A1:F20', 'summary'),
        @('Labels', 'A1:G9', 'labels'),
        @('Occurrences', 'A1:F9', 'occurrences'),
        @('Formats', 'A1:D9', 'formats')
    )) {
        $sheet = $book.Worksheets.Item($item[0])
        $sheet.PageSetup.PrintArea = $item[1]
        $sheet.PageSetup.Orientation = 2
        $sheet.PageSetup.Zoom = $false
        $sheet.PageSetup.FitToPagesWide = 1
        $sheet.PageSetup.FitToPagesTall = 1
        $sheet.ExportAsFixedFormat(0, (Join-Path $qaPath ($item[2] + '.pdf')))
    }
    'Native Excel verified formula counts, label edit response and restoration, and exported all four sheet previews.' |
        Set-Content -LiteralPath (Join-Path $PSScriptRoot 'excel_validation.txt') -Encoding utf8
} finally {
    if ($null -ne $book) { $book.Close($false) }
    $excel.Quit()
    [void][System.Runtime.InteropServices.Marshal]::ReleaseComObject($excel)
}
