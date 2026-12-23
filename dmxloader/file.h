// tfi 2026
#pragma once

#include "element.h"

#include <expected>
#include <map>
#include <string>
#include <string_view>

// What is wrong with a file, put after its name: "ends too early"
using Problem_t = std::string;

struct FileTree_t
{
	CDmxElement *m_pRoot;
	size_t m_nEnd;
};

std::expected< FileTree_t, Problem_t > ReadBinary( std::string_view file, size_t nHeaderSize, int nVersion, const char *pszFile );
std::expected< FileTree_t, Problem_t > ReadText( std::string_view file, size_t nHeaderSize );
std::expected< std::string, Problem_t > WriteBinary( CDmxElement *pRoot, const char *pszFile );
std::expected< std::string, Problem_t > WriteText( CDmxElement *pRoot, const char *pszFile );

// A CUtlBuffer cannot hold more, and adds a zero
inline constexpr size_t k_nMaxFileSize = INT_MAX - 1;

// A small binary file can use one long string any number of times, and every use needs a copy
inline bool TooManyCopies( size_t nCopiedBytes, size_t nFileSize )
{
	return nCopiedBytes > 100 * nFileSize;
}

// The elements of a file that is being read. The destructor deletes them unless Finish was called
class CFileTree
{
public:
	CFileTree();
	~CFileTree();
	CFileTree( const CFileTree & ) = delete;

	CDmxElement *AddElement( CUtlSymbolLarge type );
	// Gives the attribute that is there if the element has one of this name
	CDmxAttribute *AddAttribute( CDmxElement *pElement, CUtlSymbolLarge name );
	const std::vector< CDmxElement * > &Elements() const { return m_Elements; }

	// Gives the first element and deletes what it does not lead to
	CDmxElement *Finish();

private:
	std::vector< CDmxElement * > m_Elements;
	// Looking through the element would take too long if a file has a million in one
	std::map< std::pair< CDmxElement *, UtlSymLargeId_t >, CDmxAttribute * > m_Attributes;
	bool m_bFinished = false;
};
