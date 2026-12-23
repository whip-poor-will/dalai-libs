// tfi 2026
#pragma once

#include "dmxloader/dmxelement.h"

#include <vector>

// Reaches the private members of an element, the public header has it as a friend
class CDmxSerializer
{
public:
	// The id is zero at first
	static CDmxElement *NewElement( CUtlSymbolLarge type );
	static void SetId( CDmxElement *pElement, const DmObjectId_t &id );
	// DeleteElement is the one to call, this does not unregister it
	static void Destroy( CDmxElement *pElement );
};

// Does nothing if the element is gone already
void DeleteElement( CDmxElement *pElement );

// Only members of CDmxElement can make attributes, this adds one for the readers
struct NewName_t
{
	CUtlSymbolLarge m_Symbol;
};

// Does not look whether the name is there already
template <>
CDmxAttribute *CDmxElement::SetValue( const char *, const NewName_t &name );

DmObjectId_t RandomId();

// The root comes first, the others follow level by level. Not recursive, a tree can be deep or a circle
std::vector< CDmxElement * > ReachableFrom( CDmxElement *pRoot );
