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

rm -f "$out"

# no ld -r for COFF, rename everything private instead
case $out in *.lib)
	llvm-ar qcsL "$out" "$@"
	llvm-nm --extern-only --defined-only -f posix "$out" | awk 'NF > 1 { print $1 }' |
		grep -vE "^\?(\?_?[0-9A-Z])?([A-Za-z_0-9]+@)?($public|g_pParticleSystemMgr|s_pRandomFloats)@@" |
		sort -u | sed "s/.*/& &\$${out%.lib}/" > "$out.names"
	# blank the linker directives, they still use the old names and ask for libc++.lib
	echo > "$out.notes"
	llvm-objcopy --update-section=.drectve="$out.notes" --redefine-syms="$out.names" "$out"
	exit
esac

nm "$@" | awk '$2 ~ /[TDBR]/ { print $3 }' |
	grep -E "^(_ZN?K?[0-9]+($public)|g_pParticleSystemMgr$|s_pRandomFloats$)" |
	grep -v NewName_t > "$out.public"

ld -r --force-group-allocation -o "$out.o" "$@"
objcopy --keep-global-symbols="$out.public" "$out.o"
ar rcs "$out" "$out.o"
