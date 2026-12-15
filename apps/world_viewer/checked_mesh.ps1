# Wicked v0.72.156 returns a real bool for both DX12 buffer paths, then
# checks it only in assert. Stop before SetName / SRV creation on failure.
param(
    [Parameter(Mandatory)][string]$Source,
    [Parameter(Mandatory)][string]$Destination
)
$ErrorActionPreference = 'Stop'
$text = [IO.File]::ReadAllText($Source)
$pattern = [regex]'(bool success = device->CreateBuffer2\(&bd, init_callback, &generalBuffer(?:, &suballoc\.alias, suballoc\.allocation\.byte_offset)?\);\s*)assert\(success\);'
if ($pattern.Matches($text).Count -ne 2) {
    throw 'Expected the two Wicked v0.72.156 mesh allocation paths'
}
$guarded = $pattern.Replace($text, '$1if (!success) throw std::runtime_error("Wicked mesh CreateBuffer2 failed");')
# The client links this symbol so a stale upstream library cannot silently
# bypass the adapter. No engine ABI or graphics device interface change.
$output = '#include <stdexcept>' + [Environment]::NewLine + $guarded + @'

void GenesisCreateMeshRenderData(wi::scene::MeshComponent& mesh)
{
    mesh.CreateRenderData();
}
'@
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination)) | Out-Null
if (![IO.File]::Exists($Destination) -or [IO.File]::ReadAllText($Destination) -cne $output) {
    [IO.File]::WriteAllText($Destination, $output)
}
