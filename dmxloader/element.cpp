// tfi 2026
#include "element.h"
#include "memory.h"
#include "warning.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <random>
#include <unordered_set>

CDmxElement *CDmxSerializer::NewElement( CUtlSymbolLarge type )
{
	CDmxElement *pElement = ::new ( Allocate( sizeof( CDmxElement ) ) ) CDmxElement( type.String() );
	Register( pElement );
	return pElement;
}

void CDmxSerializer::SetId( CDmxElement *pElement, const DmObjectId_t &id )
{
	pElement->SetId( id );
}

void CDmxSerializer::Destroy( CDmxElement *pElement )
{
	pElement->~CDmxElement();
}

void DeleteElement( CDmxElement *pElement )
{
	if ( Unregister( pElement ) )
		CDmxSerializer::Destroy( pElement );
}

static uint64 RandomSeed()
{
	std::random_device device;
	return static_cast< uint64 >( device() ) << 32 | device();
}

DmObjectId_t RandomId()
{
	// std::random_device would be far too slow for every id, a file can have a million elements
	static thread_local std::mt19937_64 s_Random( RandomSeed() );
	return std::bit_cast< DmObjectId_t >( std::array { s_Random(), s_Random() } );
}

std::vector< CDmxElement * > ReachableFrom( CDmxElement *pRoot )
{
	std::vector< CDmxElement * > found;
	std::unordered_set< const CDmxElement * > seen;
	const auto Add = [&]( CDmxElement *pElement )
	{
		if ( pElement && seen.insert( pElement ).second )
			found.push_back( pElement );
	};
	Add( pRoot );
	for ( size_t i = 0; i < found.size(); i++ )
	{
		const CDmxElement *pElement = found[i];
		for ( int k = 0; k < pElement->AttributeCount(); k++ )
		{
			const CDmxAttribute *pAttribute = pElement->GetAttribute( k );
			Add( pAttribute->GetValue< CDmxElement * >() );
			for ( CDmxElement *pItem : pAttribute->GetArray< CDmxElement * >() )
				Add( pItem );
		}
	}
	return found;
}

CDmxElement *CreateDmxElement( const char *pType )
{
	WarnWithoutContext( "CreateDmxElement" );
	CDmxElement *pElement = CDmxSerializer::NewElement( MakeSymbol( OrEmpty( pType ) ) );
	pElement->SetId( RandomId() );
	return pElement;
}

void CleanupDMX( CDmxElement *pRoot )
{
	for ( CDmxElement *pElement : ReachableFrom( pRoot ) )
		DeleteElement( pElement );
}

// The type has to be a symbol already
CDmxElement::CDmxElement( const char *pType )
	: m_Id(), m_Type( reinterpret_cast< UtlSymLargeId_t >( pType ) ), m_nLockCount( 0 ), m_bResortNeeded( false ), m_bIsMarkedForDeletion( false )
{
}

CDmxElement::~CDmxElement()
{
	RemoveAllAttributes();
}

int CDmxElement::FindAttribute( const char *pAttributeName ) const
{
	const auto found = std::ranges::find_if( m_Attributes, [&]( const CDmxAttribute *p ) { return !std::strcmp( p->GetName(), OrEmpty( pAttributeName ) ); } );
	return found != m_Attributes.end() ? found - m_Attributes.begin() : -1;
}

bool CDmxElement::HasAttribute( const char *pAttributeName ) const
{
	return FindAttribute( pAttributeName ) >= 0;
}

CDmxAttribute *CDmxElement::GetAttribute( const char *pAttributeName )
{
	return GetAttribute( FindAttribute( pAttributeName ) );
}

const CDmxAttribute *CDmxElement::GetAttribute( const char *pAttributeName ) const
{
	return GetAttribute( FindAttribute( pAttributeName ) );
}

int CDmxElement::AttributeCount() const
{
	return m_Attributes.Count();
}

CDmxAttribute *CDmxElement::GetAttribute( int nIndex )
{
	return m_Attributes.IsValidIndex( nIndex ) ? m_Attributes[nIndex] : nullptr;
}

const CDmxAttribute *CDmxElement::GetAttribute( int nIndex ) const
{
	return m_Attributes.IsValidIndex( nIndex ) ? m_Attributes[nIndex] : nullptr;
}

CUtlSymbolLarge CDmxElement::GetType() const
{
	return m_Type;
}

const char *CDmxElement::GetTypeString() const
{
	return m_Type.String();
}

const char *CDmxElement::GetName() const
{
	return GetValueString( "name" );
}

const DmObjectId_t &CDmxElement::GetId() const
{
	return m_Id;
}

void CDmxElement::SetId( const DmObjectId_t &id )
{
	m_Id = id;
}

// Mods still call this
void CDmxElement::LockForChanges( bool )
{
}

template <>
CDmxAttribute *CDmxElement::SetValue( const char *, const NewName_t &name )
{
	CDmxAttribute *pAttribute = ::new ( Allocate( sizeof( CDmxAttribute ) ) ) CDmxAttribute( name.m_Symbol );
	// This keeps the order of adding
	m_Attributes.InsertNoSort( pAttribute );
	return pAttribute;
}

CDmxAttribute *CDmxElement::AddAttribute( const char *pAttributeName )
{
	if ( CDmxAttribute *pAttribute = GetAttribute( pAttributeName ) )
		return pAttribute;
	return SetValue( nullptr, NewName_t { MakeSymbol( OrEmpty( pAttributeName ) ) } );
}

void CDmxElement::RemoveAttribute( const char *pAttributeName )
{
	RemoveAttributeByPtr( GetAttribute( pAttributeName ) );
}

void CDmxElement::RemoveAttributeByPtr( CDmxAttribute *pAttribute )
{
	const auto found = std::ranges::find( m_Attributes, pAttribute );
	if ( found == m_Attributes.end() )
		return;
	m_Attributes.Remove( static_cast< int >( found - m_Attributes.begin() ) );
	pAttribute->~CDmxAttribute();
}

void CDmxElement::RemoveAllAttributes()
{
	for ( CDmxAttribute *pAttribute : m_Attributes )
		pAttribute->~CDmxAttribute();
	m_Attributes.RemoveAll();
}

void CDmxElement::RenameAttribute( const char *pAttributeName, const char *pNewName )
{
	CDmxAttribute *pAttribute = GetAttribute( pAttributeName );
	if ( !pAttribute )
		return;
	if ( HasAttribute( pNewName ) )
		return Warn( std::format( "Attribute \"{}\" cannot be renamed to \"{}\", there already is one", OrEmpty( pAttributeName ), OrEmpty( pNewName ) ) );
	pAttribute->SetName( pNewName );
}

void CDmxElement::SetName( const char *pName )
{
	SetValue( "name", pName );
}
