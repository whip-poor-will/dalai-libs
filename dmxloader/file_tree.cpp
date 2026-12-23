// tfi 2026
#include "file.h"
#include "memory.h"

#include <algorithm>

CFileTree::CFileTree()
{
	RememberNewest();
}

CFileTree::~CFileTree()
{
	if ( m_bFinished )
		return;
	for ( CDmxElement *pElement : m_Elements )
		DeleteElement( pElement );
	ForgetNewest();
}

CDmxElement *CFileTree::AddElement( CUtlSymbolLarge type )
{
	return m_Elements.emplace_back( CDmxSerializer::NewElement( type ) );
}

CDmxAttribute *CFileTree::AddAttribute( CDmxElement *pElement, CUtlSymbolLarge name )
{
	CDmxAttribute *&pAttribute = m_Attributes[{ pElement, name }];
	if ( !pAttribute )
		pAttribute = pElement->SetValue( nullptr, NewName_t { name } );
	return pAttribute;
}

CDmxElement *CFileTree::Finish()
{
	m_bFinished = true;
	CDmxElement *pRoot = m_Elements.front();
	std::vector< CDmxElement * > wanted = ReachableFrom( pRoot );
	std::ranges::sort( wanted );
	for ( CDmxElement *pElement : m_Elements )
	{
		if ( !std::ranges::binary_search( wanted, pElement ) )
			DeleteElement( pElement );
	}
	return pRoot;
}
