#!/bin/sh -e
# Hides everything but the public interface, otherwise the linker mixes it with the game's own copies
out=$1
shift

public='CParticleSystemMgr|CParticleSystemDefinition|CParticleCollection|CParticleOperatorInstance
|CParticleAttributeAddressTable|C4VInterpolatedAttributeIterator|CSheet|CDmxElement|CDmxAttribute
|GetParticleManifest|GetExtendedRenderList|GenerateExtendedSortedIndexList
|BeginDMXContext|EndDMXContext|DecommitDMXMemory|DMXAlloc
|CreateDmxElement|CleanupDMX|SerializeDMX|UnserializeDMX'
public=$(echo "$public" | tr -d '\n')

nm "$@" | awk '$2 ~ /[TDBR]/ { print $3 }' |
	grep -E "^(_ZN?K?[0-9]+($public)|g_pParticleSystemMgr$|s_pRandomFloats$)" |
	grep -v NewName_t > "$out.public"

ld -r --force-group-allocation -o "$out.o" "$@"
objcopy --keep-global-symbols="$out.public" "$out.o"
rm -f "$out"
ar rcs "$out" "$out.o"
