// tfi 2026
#include "tier0/platform.h"
#include "bitmap/psheet.h"
#include "tier1/utlbuffer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

// Effects can ask for numbers up to 1024 and every sequence takes 74 KB
static constexpr int k_nMaxSequences = 1025;
static constexpr int k_nMaxFrames = 32767;

struct Frame_t
{
	float m_flSeconds;
	std::array< std::array< float, 4 >, MAX_IMAGES_PER_FRAME_IN_MEMORY > m_Images;
};

static float ReadFinite( CUtlBuffer &buf )
{
	const float flValue = buf.GetFloat();
	return std::isfinite( flValue ) ? flValue : 0;
}

static std::optional< std::vector< Frame_t > > ReadFrames( CUtlBuffer &buf, int nImages )
{
	const int nFrames = buf.GetInt();
	ReadFinite( buf );
	const int nFrameBytes = ( 1 + 4 * nImages ) * sizeof( float );
	if ( !buf.IsValid() || nFrames < 0 || nFrames > std::min( k_nMaxFrames, buf.GetBytesRemaining() / nFrameBytes ) )
		return std::nullopt;

	std::vector< Frame_t > frames( nFrames );
	for ( Frame_t &frame : frames )
	{
		frame.m_flSeconds = std::max( ReadFinite( buf ), 0.0f );
		for ( int i = 0; i < nImages; i++ )
		{
			std::array< float, 4 > corners;
			for ( float &flCorner : corners )
				flCorner = ReadFinite( buf );
			if ( i < MAX_IMAGES_PER_FRAME_IN_MEMORY )
				frame.m_Images[i] = corners;
		}
		if ( nImages == 1 )
			frame.m_Images[1] = frame.m_Images[0];
	}
	return frames;
}

static SheetSequenceSample_t MakeSample( const Frame_t &now, const Frame_t &next, float flBlend )
{
	SheetSequenceSample_t sample;
	sample.m_fBlendFactor = flBlend;
	for ( int i = 0; i < MAX_IMAGES_PER_FRAME_IN_MEMORY; i++ )
	{
		const auto &[l0, t0, r0, b0] = now.m_Images[i];
		const auto &[l1, t1, r1, b1] = next.m_Images[i];
		sample.m_TextureCoordData[i] = { l0, t0, r0, b0, l1, t1, r1, b1 };
	}
	return sample;
}

// Samples the sequence at even intervals
static void FillSamples( std::span< SheetSequenceSample_t > samples, const std::vector< Frame_t > &frames, bool bClamp )
{
	float flTotal = 0;
	for ( const Frame_t &frame : frames )
		flTotal += frame.m_flSeconds;

	size_t nFrame = 0;
	float flFrameStart = 0;
	for ( size_t i = 0; i < samples.size(); i++ )
	{
		const float flTime = flTotal * i / samples.size();
		while ( nFrame + 1 < frames.size() && flTime >= flFrameStart + frames[nFrame].m_flSeconds )
			flFrameStart += frames[nFrame++].m_flSeconds;
		const size_t nNext = nFrame + 1 < frames.size() ? nFrame + 1 : bClamp ? nFrame : 0;
		const float flSeconds = frames[nFrame].m_flSeconds;
		samples[i] = MakeSample( frames[nFrame], frames[nNext], flSeconds > 0 ? std::clamp( ( flTime - flFrameStart ) / flSeconds, 0.0f, 1.0f ) : 0 );
	}
}

CSheet::CSheet()
{
}

CSheet::CSheet( CUtlBuffer &buf )
{
	const int nVersion = buf.GetInt();
	const int nSequences = buf.GetInt();
	const int nImages = nVersion == 0 ? 1 : MAX_IMAGES_PER_FRAME_ON_DISK;
	for ( int i = 0; i < nSequences && buf.IsValid(); i++ )
	{
		const int nSequence = buf.GetInt();
		const int nFlags = buf.GetInt();
		const auto frames = ReadFrames( buf, nImages );
		if ( !frames || nSequence < 0 || nSequence >= k_nMaxSequences )
			break;
		if ( nSequence >= m_SheetInfo.Count() )
		{
			const int nFirst = m_SheetInfo.AddMultipleToTail( nSequence + 1 - m_SheetInfo.Count() );
			std::fill( m_SheetInfo.Base() + nFirst, m_SheetInfo.Base() + nSequence + 1, SheetInfo_t {} );
		}
		SheetInfo_t &info = m_SheetInfo[nSequence];
		if ( frames->empty() || info.m_pSamples )
			continue;
		const int nSamples = frames->size() == 1 ? 1 : SEQUENCE_SAMPLE_COUNT;
		info = { new SheetSequenceSample_t[nSamples], uint8( nFlags ), false, int16( frames->size() ), 0 };
		for ( const Frame_t &frame : *frames )
			info.m_flFrameSpan += frame.m_flSeconds;
		FillSamples( std::span( info.m_pSamples, nSamples ), *frames, nFlags & SEQ_FLAG_CLAMP );
	}

	const auto sequences = std::span( m_SheetInfo.Base(), m_SheetInfo.Count() );
	const auto first = std::ranges::find_if( sequences, &SheetInfo_t::m_pSamples );
	if ( first == sequences.end() )
	{
		m_SheetInfo.RemoveAll();
		return;
	}
	for ( SheetInfo_t &info : sequences )
	{
		if ( info.m_pSamples )
			continue;
		info = *first;
		info.m_bSequenceIsCopyOfAnotherSequence = true;
	}
}

CSheet::~CSheet()
{
	for ( const SheetInfo_t &info : m_SheetInfo )
	{
		if ( !info.m_bSequenceIsCopyOfAnotherSequence )
			delete[] info.m_pSamples;
	}
}

const SheetSequenceSample_t *CSheet::GetSampleForSequence( float flAge, float flAgeScale, int nSequence, bool bForceLoop )
{
	if ( m_SheetInfo.IsEmpty() )
		return nullptr;
	const auto first = std::ranges::find_if( m_SheetInfo, [this]( const SheetInfo_t &info ) { return !info.m_bSequenceIsCopyOfAnotherSequence; } );
	const SheetInfo_t &info = m_SheetInfo.IsValidIndex( nSequence ) ? m_SheetInfo[nSequence] : *first;
	if ( info.m_nNumFrames == 1 )
		return info.m_pSamples;
	const float flSample = flAge * flAgeScale;
	if ( !std::isfinite( flSample ) )
		return info.m_pSamples;
	const bool bClamp = info.m_SeqFlags & SEQ_FLAG_CLAMP && !bForceLoop;
	const float flInside = bClamp
		? std::clamp( flSample, 0.0f, SEQUENCE_SAMPLE_COUNT - 1.0f )
		: flSample - std::floor( flSample / SEQUENCE_SAMPLE_COUNT ) * SEQUENCE_SAMPLE_COUNT;
	return &info.m_pSamples[std::min( int( flInside ), SEQUENCE_SAMPLE_COUNT - 1 )];
}
