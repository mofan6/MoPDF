param(
    [Parameter(Mandatory)][string]$Path,
    [Parameter(Mandatory)][ValidatePattern('^[a-fA-F0-9]{40}$')][string]$Thumbprint
)
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Path).Path
if ([IO.Path]::GetExtension($exe) -ne '.exe') { throw 'Expected an executable' }

# The signing key stays in the Windows certificate store or its hardware provider.
$certificate = Get-ChildItem -LiteralPath 'Cert:\CurrentUser\My','Cert:\LocalMachine\My' -CodeSigningCert |
    Where-Object { $_.Thumbprint -eq $Thumbprint -and $_.HasPrivateKey } |
    Select-Object -First 1
if (-not $certificate) { throw 'Code signing certificate with private key not found' }
if (-not $certificate.Verify()) { throw 'The signing certificate did not pass Windows trust checks' }

$options = @{
    Certificate = $certificate
    HashAlgorithm = 'SHA256'
    TimestampServer = 'http://timestamp.digicert.com'
    IncludeChain = 'NotRoot'
}
$null = Set-AuthenticodeSignature -LiteralPath $exe @options
$signed = Get-AuthenticodeSignature -LiteralPath $exe
if ($signed.Status -ne 'Valid' -or $signed.SignerCertificate.Thumbprint -ne $Thumbprint -or
    -not $signed.TimeStamperCertificate) {
    throw "Authenticode signature or timestamp verification failed for $exe ($($signed.Status))"
}
