// tfi 2026
#pragma once

#include "file.h"

// Stops at the most that a buffer can hold
class CFileOutput
{
public:
	void Add( std::string_view bytes )
	{
		m_bFull |= bytes.size() > k_nMaxFileSize - m_Bytes.size();
		if ( !m_bFull )
			m_Bytes += bytes;
	}

	bool IsFull() const { return m_bFull; }

	std::expected< std::string, Problem_t > Finish()
	{
		if ( m_bFull )
			return std::unexpected( "cannot be written: it would be larger than 2 GB" );
		return std::move( m_Bytes );
	}

private:
	std::string m_Bytes;
	bool m_bFull = false;
};
