// tfi 2026
#pragma once

#include "datamodel/dmattributetypes.h"

#include <string_view>

class CDmxElement;

// Lives until the context ends, or until ForgetNewest for what came after RememberNewest
void *Allocate( size_t nSize );
// The same name always gives the same symbol until the context ends
CUtlSymbolLarge MakeSymbol( std::string_view name );

// Callers may leave out a name
inline const char *OrEmpty( const char *pszText ) { return pszText ? pszText : ""; }

void WarnWithoutContext( const char *pszFunction );

void RememberNewest();
void ForgetNewest();

void Register( CDmxElement *pElement );
// False if the element is gone already
bool Unregister( CDmxElement *pElement );
