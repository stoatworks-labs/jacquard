/**
	jqtest -- weave Jacquard offline, and read the cloth back out of it.

	Every check renders a synthetic source through the REAL plugin class in a
	headless GL context, or drives the plugin's own loom with no GL at all,
	and measures rather than eyeballs.

		jqtest --out /tmp/frame.png     a picture, on the test card
		jqtest --list                   every parameter, its kind and default
		jqtest --names                  every name 16 characters or fewer, unique
		jqtest --optimal                every pick the loom weaves costs exactly what
		                                an exhaustive search over colour and pattern
		                                finds (no GL)
		jqtest --floats                 no warp or weft float in the cloth runs past
		                                Max Float, in every structure mode
		jqtest --coverage               each structure's weft coverage on a flat
		                                field is its stated ratio
		jqtest --twill                  a twill's diagonal runs at atan( pick height /
		                                end width ), by the autocorrelation peak
		jqtest --shuttle                every pick shows one weft colour, a shuttle's
		jqtest --distance               from a distance the cloth is the picture
		jqtest --resize                 a resize mid-run keeps the shuttles and the
		                                loom's memory
		jqtest --alpha                  the cloth is opaque over a clip with alpha
		jqtest --readback               a repeat draw of an instant (Resolume's
		                                preview, output, thumbnails) weaves
		                                nothing and draws what one draw would
		jqtest --glstate                the host's GL state comes back as it was,
		                                and none of it reaches the passes
		jqtest --construct              a constructor takes microseconds and
		                                touches no file
		jqtest --negative               every check above can FAIL
		jqtest --bench                  the render cost, and the CPU encoder's share
		jqtest --dump-shaders DIR       the exact GLSL the plugin compiles
		jqtest --pipe                   raw frames in, raw frames out

	Every GL check takes `--size WxH`. Run each at two rasters at least -- the
	one you develop at and 320x180, which is what CI uses.
	JQTEST_RENDERER=software asks for Apple's software renderer, which is what
	CI's macOS runner has. AGENTS.md has one line per check on where each
	tolerance comes from.

	`--repeat N` draws every frame N times at the same host time, the way
	Resolume draws its preview, its output and its thumbnails; `--host-ms`
	sends the host time in milliseconds, as Resolume does, not seconds.

	`--script` is a plain text file of `frame  Parameter Name  value` lines,
	the fleet's format. Sliders ramp between cues; options, booleans, integers
	and events STEP (they hold the earlier cue's value until the next cue's
	frame). `--pipe` takes the fleet's frame format:

		ffmpeg -i in.mov -f rawvideo -pix_fmt rgba - \
		  | jqtest --pipe --size 1920x1080 [--script cues.txt] \
		  | ffmpeg -f rawvideo -pix_fmt rgba -s 1920x1080 -i - out.mov
*/

#include "Controls.h"
#include "Diag.h"
#include "Encoder.h"
#include "Jacquard.h"
#include "Loom.h"
#include "Palette.h"
#include "Shaders.h"
#include "Weave.h"

#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <sys/stat.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace jacquard;

namespace
{
/// Every frame drawn this many times at the same host time (`--repeat N`),
/// and the unit the host time is sent in: 1 for seconds, 1000 for
/// milliseconds (`--host-ms`, as Resolume sends it).
int gRepeat      = 1;
double gHostUnit = 1.0;

//---------------------------------------------------------------------------
// A PNG writer. zlib ships with the OS, so this is a few chunk headers and a
// CRC rather than a dependency.
//---------------------------------------------------------------------------
void putU32( std::vector< unsigned char >& out, uint32_t value )
{
	out.push_back( static_cast< unsigned char >( value >> 24 ) );
	out.push_back( static_cast< unsigned char >( value >> 16 ) );
	out.push_back( static_cast< unsigned char >( value >> 8 ) );
	out.push_back( static_cast< unsigned char >( value ) );
}

void putChunk( std::vector< unsigned char >& out, const char* type, const std::vector< unsigned char >& data )
{
	putU32( out, static_cast< uint32_t >( data.size() ) );
	const size_t start = out.size();
	out.insert( out.end(), type, type + 4 );
	out.insert( out.end(), data.begin(), data.end() );
	uLong crc = crc32( 0L, Z_NULL, 0 );
	crc       = crc32( crc, out.data() + start, static_cast< uInt >( 4 + data.size() ) );
	putU32( out, static_cast< uint32_t >( crc ) );
}

bool writePng( const std::string& path, int width, int height, const std::vector< unsigned char >& rgba )
{
	std::vector< unsigned char > raw;
	raw.reserve( static_cast< size_t >( height ) * ( 1 + static_cast< size_t >( width ) * 4 ) );
	for( int y = 0; y < height; ++y )
	{
		raw.push_back( 0 );//filter: none
		const unsigned char* row = rgba.data() + static_cast< size_t >( y ) * width * 4;
		raw.insert( raw.end(), row, row + static_cast< size_t >( width ) * 4 );
	}

	uLongf compressedSize = compressBound( static_cast< uLong >( raw.size() ) );
	std::vector< unsigned char > compressed( compressedSize );
	if( compress2( compressed.data(), &compressedSize, raw.data(), static_cast< uLong >( raw.size() ), 6 ) != Z_OK )
		return false;
	compressed.resize( compressedSize );

	std::vector< unsigned char > png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };

	std::vector< unsigned char > ihdr;
	putU32( ihdr, static_cast< uint32_t >( width ) );
	putU32( ihdr, static_cast< uint32_t >( height ) );
	ihdr.push_back( 8 );//bit depth
	ihdr.push_back( 6 );//truecolour with alpha
	ihdr.push_back( 0 );
	ihdr.push_back( 0 );
	ihdr.push_back( 0 );
	putChunk( png, "IHDR", ihdr );
	putChunk( png, "IDAT", compressed );
	putChunk( png, "IEND", {} );

	FILE* file = fopen( path.c_str(), "wb" );
	if( file == nullptr )
		return false;
	const size_t written = fwrite( png.data(), 1, png.size(), file );
	fclose( file );
	return written == png.size();
}

//---------------------------------------------------------------------------
// Sources. Rows are top-first in every source, the way a picture is, and
// flipped on the way into GL. The checks read back through the same flip,
// so "row 0" is the top of the picture everywhere in this file.
//---------------------------------------------------------------------------
using Image = std::vector< unsigned char >;

/// The test card: a sky gradient over a warm ground, a row of greys, eight
/// colour patches, a specular highlight, and a disc on a slow Lissajous path
/// so consecutive frames differ.
Image buildCard( int width, int height, int frame )
{
	Image card( static_cast< size_t >( width ) * height * 4 );

	const float w = static_cast< float >( width );
	const float h = static_cast< float >( height );
	const float t = static_cast< float >( frame );

	const float discX = 0.5f * w + 0.30f * w * std::sin( t * 0.05f );
	const float discY = 0.42f * h + 0.12f * h * std::sin( t * 0.037f + 1.1f );
	const float discR = 0.12f * h;

	for( int y = 0; y < height; ++y )
	{
		for( int x = 0; x < width; ++x )
		{
			const float u = ( static_cast< float >( x ) + 0.5f ) / w;
			const float v = ( static_cast< float >( y ) + 0.5f ) / h;

			float r, g, b;
			if( v < 0.55f )
			{
				const float k = v / 0.55f;
				r             = 0.15f + 0.55f * k;
				g             = 0.35f + 0.45f * k;
				b             = 0.95f - 0.15f * k;
			}
			else
			{
				r = 0.42f;
				g = 0.33f;
				b = 0.22f;
			}

			if( v > 0.84f )
			{
				const int step = std::min( 10, static_cast< int >( u * 11.0f ) );
				r = g = b = static_cast< float >( step ) / 10.0f;
			}
			else if( v > 0.66f && v < 0.80f )
			{
				static const float patches[ 8 ][ 3 ] = {
					{ 0.75f, 0.12f, 0.10f }, { 0.20f, 0.60f, 0.20f }, { 0.12f, 0.20f, 0.75f },
					{ 0.10f, 0.65f, 0.70f }, { 0.70f, 0.15f, 0.60f }, { 0.90f, 0.80f, 0.15f },
					{ 0.87f, 0.64f, 0.52f },//skin
					{ 0.03f, 0.03f, 0.03f },//deep shadow
				};
				const int patch = std::min( 7, static_cast< int >( u * 8.0f ) );
				r               = patches[ patch ][ 0 ];
				g               = patches[ patch ][ 1 ];
				b               = patches[ patch ][ 2 ];
			}

			const float hx = u - 0.85f, hy = v - 0.15f;
			if( hx * hx + hy * hy < 0.0015f )
				r = g = b = 1.0f;

			const float dx   = static_cast< float >( x ) + 0.5f - discX;
			const float dy   = static_cast< float >( y ) + 0.5f - discY;
			const float dist = std::sqrt( dx * dx + dy * dy );
			if( dist < discR )
			{
				const float edge = std::min( 1.0f, ( discR - dist ) / ( discR * 0.2f ) );
				r                = r + ( 0.95f - r ) * edge;
				g                = g + ( 0.55f - g ) * edge;
				b                = b + ( 0.15f - b ) * edge;
			}

			const size_t i = ( static_cast< size_t >( y ) * width + x ) * 4;
			card[ i + 0 ]  = static_cast< unsigned char >( std::clamp( r, 0.0f, 1.0f ) * 255.0f + 0.5f );
			card[ i + 1 ]  = static_cast< unsigned char >( std::clamp( g, 0.0f, 1.0f ) * 255.0f + 0.5f );
			card[ i + 2 ]  = static_cast< unsigned char >( std::clamp( b, 0.0f, 1.0f ) * 255.0f + 0.5f );
			card[ i + 3 ]  = 255;
		}
	}
	return card;
}

Image buildFlat( int width, int height, unsigned char r, unsigned char g, unsigned char b )
{
	Image image( static_cast< size_t >( width ) * height * 4 );
	for( size_t i = 0; i < image.size(); i += 4 )
	{
		image[ i + 0 ] = r;
		image[ i + 1 ] = g;
		image[ i + 2 ] = b;
		image[ i + 3 ] = 255;
	}
	return image;
}

/// A random picture: 6 x 6 pixel blocks of hashed colour, so every crossing
/// sees an arbitrary target and every structure turns up somewhere.
Image buildNoise( int width, int height, uint32_t seed )
{
	Image image( static_cast< size_t >( width ) * height * 4 );
	for( int y = 0; y < height; ++y )
		for( int x = 0; x < width; ++x )
		{
			const uint32_t h = weave::Hash( seed, static_cast< uint32_t >( x / 6 ), static_cast< uint32_t >( y / 6 ) );
			unsigned char* p = image.data() + ( static_cast< size_t >( y ) * width + x ) * 4;
			p[ 0 ]           = static_cast< unsigned char >( h & 0xFF );
			p[ 1 ]           = static_cast< unsigned char >( ( h >> 8 ) & 0xFF );
			p[ 2 ]           = static_cast< unsigned char >( ( h >> 16 ) & 0xFF );
			p[ 3 ]           = 255;
		}
	return image;
}

/// A black ground crossed by bright picks, the look that filming v0.1.0
/// found wanting: two orange figures and a thin white bar on pure black
/// (`figures`), or one pale gold disc (`disc`). Every pick through a figure
/// is a bright pick that must be tied across the black on either side.
Image buildGround( int width, int height, bool disc )
{
	Image image = buildFlat( width, height, 0, 0, 0 );
	struct Ellipse
	{
		float cx, cy, rx, ry;
		unsigned char r, g, b;
	};
	const float aspect = static_cast< float >( width ) / static_cast< float >( height );
	const Ellipse figures[] = { { 0.30f, 0.55f, 0.06f, 0.35f, 242, 140, 38 }, { 0.68f, 0.45f, 0.05f, 0.30f, 242, 140, 38 } };
	const Ellipse round[]   = { { 0.5f, 0.5f, 0.3f / aspect, 0.3f, 230, 204, 77 } };
	const Ellipse* shapes   = disc ? round : figures;
	const int count         = disc ? 1 : 2;
	for( int y = 0; y < height; ++y )
		for( int x = 0; x < width; ++x )
		{
			const float u    = ( static_cast< float >( x ) + 0.5f ) / static_cast< float >( width );
			const float v    = ( static_cast< float >( y ) + 0.5f ) / static_cast< float >( height );
			unsigned char* p = image.data() + ( static_cast< size_t >( y ) * width + x ) * 4;
			for( int k = 0; k < count; ++k )
			{
				const float dx = ( u - shapes[ k ].cx ) / shapes[ k ].rx, dy = ( v - shapes[ k ].cy ) / shapes[ k ].ry;
				if( dx * dx + dy * dy < 1.0f )
				{
					p[ 0 ] = shapes[ k ].r;
					p[ 1 ] = shapes[ k ].g;
					p[ 2 ] = shapes[ k ].b;
				}
			}
			if( !disc && u > 0.86f && u < 0.875f )
				p[ 0 ] = p[ 1 ] = p[ 2 ] = 255;
		}
	return image;
}

//---------------------------------------------------------------------------
// GL plumbing.
//---------------------------------------------------------------------------
CGLContextObj createContext()
{
	const CGLPixelFormatAttribute accelerated[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFAAccelerated,
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};
	const CGLPixelFormatAttribute software[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};
	//JQTEST_RENDERER=software asks for Apple's software renderer by id, on a
	//Mac that has a GPU. It is what a GPU-less CI runner falls back to, and it
	//is not repeatable at the last bit (repousse's CI failed by one ulp), so a
	//check that only holds on this Mac's GPU is found here before CI finds it.
	const CGLPixelFormatAttribute generic[] = {
		kCGLPFAOpenGLProfile, static_cast< CGLPixelFormatAttribute >( kCGLOGLPVersion_GL4_Core ),
		kCGLPFARendererID, static_cast< CGLPixelFormatAttribute >( kCGLRendererGenericFloatID ),
		kCGLPFAColorSize, static_cast< CGLPixelFormatAttribute >( 24 ),
		kCGLPFAAlphaSize, static_cast< CGLPixelFormatAttribute >( 8 ),
		static_cast< CGLPixelFormatAttribute >( 0 )
	};

	CGLPixelFormatObj format = nullptr;
	GLint formatCount        = 0;
	const char* renderer     = std::getenv( "JQTEST_RENDERER" );
	if( renderer != nullptr && std::strcmp( renderer, "software" ) == 0 )
	{
		if( CGLChoosePixelFormat( generic, &format, &formatCount ) != kCGLNoError || format == nullptr )
			return nullptr;
		std::fprintf( stderr, "jqtest: JQTEST_RENDERER=software, Apple's software renderer\n" );
	}
	else if( CGLChoosePixelFormat( accelerated, &format, &formatCount ) != kCGLNoError || format == nullptr )
	{
		if( CGLChoosePixelFormat( software, &format, &formatCount ) != kCGLNoError || format == nullptr )
			return nullptr;
	}

	CGLContextObj context = nullptr;
	const CGLError error  = CGLCreateContext( format, nullptr, &context );
	CGLDestroyPixelFormat( format );
	if( error != kCGLNoError )
		return nullptr;

	CGLSetCurrentContext( context );
	return context;
}

GLuint makeTexture( int width, int height, GLint internalFormat, GLenum type, const void* pixels )
{
	GLuint texture = 0;
	glGenTextures( 1, &texture );
	glBindTexture( GL_TEXTURE_2D, texture );
	glTexImage2D( GL_TEXTURE_2D, 0, internalFormat, width, height, 0, GL_RGBA, type, pixels );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glBindTexture( GL_TEXTURE_2D, 0 );
	return texture;
}

GLuint makeFramebuffer( GLuint texture )
{
	GLuint fbo = 0;
	glGenFramebuffers( 1, &fbo );
	glBindFramebuffer( GL_FRAMEBUFFER, fbo );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0 );
	return fbo;
}

Image flipRows( const Image& image, int width, int height )
{
	Image flipped( image.size() );
	const size_t stride = static_cast< size_t >( width ) * 4;
	for( int y = 0; y < height; ++y )
		std::copy( image.begin() + static_cast< long >( ( height - 1 - y ) * stride ), image.begin() + static_cast< long >( ( height - y ) * stride ),
		           flipped.begin() + static_cast< long >( y * stride ) );
	return flipped;
}

//---------------------------------------------------------------------------
// Parameters by display name, so the automation reads as English.
//---------------------------------------------------------------------------
struct NamedParameter
{
	std::string name;
	unsigned int index;
	unsigned int type;
	float value;
	float low;
	float high;
};

const char* kindName( const NamedParameter& p )
{
	if( p.index >= Jacquard::PT_ABOUT_FIRST )
		return "about";
	switch( p.type )
	{
	case FF_TYPE_BOOLEAN: return "bool";
	case FF_TYPE_EVENT: return "event";
	case FF_TYPE_OPTION: return "option";
	case FF_TYPE_INTEGER: return "integer";
	case FF_TYPE_TEXT: return "text";
	case FF_TYPE_RED: return "red";
	case FF_TYPE_GREEN: return "green";
	case FF_TYPE_BLUE: return "blue";
	case FF_TYPE_STANDARD: return "standard";
	default: return "other";
	}
}

std::vector< NamedParameter > listParameters( Jacquard& plugin )
{
	std::vector< NamedParameter > list;
	for( unsigned int i = 0; i < Jacquard::PT_COUNT; ++i )
	{
		const char* const name = plugin.GetParamName( i );
		NamedParameter p;
		p.name  = name ? name : "?";
		p.index = i;
		p.type  = plugin.GetParamType( i );
		p.value = plugin.GetFloatParameter( i );
		p.low   = 0.0f;
		p.high  = 1.0f;
		//An option's range reads back 0..1 whatever its element count, so
		//the element count is the range. An integer's real range is real.
		if( p.type == FF_TYPE_OPTION )
			p.high = static_cast< float >( std::max( 1u, plugin.GetNumParamElements( i ) ) - 1u );
		else if( p.type == FF_TYPE_INTEGER )
		{
			const RangeStruct range = plugin.GetParamRange( i );
			p.low                   = range.min;
			p.high                  = range.max;
		}
		list.push_back( p );
	}
	return list;
}

int indexOfParameter( Jacquard& plugin, const std::string& name )
{
	for( const NamedParameter& p : listParameters( plugin ) )
		if( p.name == name )
			return static_cast< int >( p.index );
	return -1;
}

/// Options, booleans, integers and events STEP between cues; sliders ramp.
/// A ramp through an option would visit every option between the two cues,
/// and a ramp through an integer would visit every grid on the way.
bool stepsBetweenCues( Jacquard& plugin, unsigned int index )
{
	const unsigned int type = plugin.GetParamType( index );
	return type == FF_TYPE_OPTION || type == FF_TYPE_BOOLEAN || type == FF_TYPE_INTEGER || type == FF_TYPE_EVENT;
}

bool applySetting( Jacquard& plugin, const std::string& assignment, std::string& error )
{
	const size_t equals = assignment.rfind( '=' );
	if( equals == std::string::npos )
	{
		error = "expected Name=Value";
		return false;
	}
	const std::string name  = assignment.substr( 0, equals );
	const std::string value = assignment.substr( equals + 1 );
	const int index         = indexOfParameter( plugin, name );
	if( index < 0 )
	{
		error = "no parameter called '" + name + "'";
		return false;
	}
	plugin.SetFloatParameter( static_cast< unsigned int >( index ), std::strtof( value.c_str(), nullptr ) );
	return true;
}

bool set( Jacquard& plugin, const char* name, float value )
{
	std::string error;
	char buffer[ 64 ];
	std::snprintf( buffer, sizeof( buffer ), "%.9g", value );
	if( applySetting( plugin, std::string( name ) + "=" + buffer, error ) )
		return true;
	std::fprintf( stderr, "%s\n", error.c_str() );
	return false;
}

//---------------------------------------------------------------------------
// A session: the plugin, its input and its output.
//---------------------------------------------------------------------------
struct Session
{
	Jacquard plugin;
	int width  = 0;
	int height = 0;

	/// Each renderAt draws the frame this many times at one host time, and
	/// sends that time in this unit; or sends none at all, as a host that
	/// never calls SetTime does.
	int repeat      = gRepeat;
	double hostUnit = gHostUnit;
	bool sendTime   = true;

	/// Run around each ProcessOpenGL, after the output is bound and cleared:
	/// `--glstate` dirties the host's state in one and reads it in the other,
	/// and `--readback` reads every draw's picture.
	std::function< void() > beforeProcess;
	std::function< void() > afterProcess;

	GLuint sourceTexture = 0;
	GLuint outputTexture = 0;
	GLuint outputFBO     = 0;
	FFGLTextureStruct inputStruct  = {};
	FFGLTextureStruct* inputs[ 1 ] = { nullptr };
	ProcessOpenGLStruct process    = {};

	void makeTargets()
	{
		sourceTexture = makeTexture( width, height, GL_RGBA8, GL_UNSIGNED_BYTE, nullptr );
		outputTexture = makeTexture( width, height, GL_RGBA8, GL_UNSIGNED_BYTE, nullptr );
		outputFBO     = makeFramebuffer( outputTexture );

		inputStruct.Width = inputStruct.HardwareWidth = static_cast< FFUInt32 >( width );
		inputStruct.Height = inputStruct.HardwareHeight = static_cast< FFUInt32 >( height );
		inputStruct.Handle                              = sourceTexture;
		inputs[ 0 ]                                     = &inputStruct;

		process.numInputTextures = 1;
		process.inputTextures    = inputs;
		process.HostFBO          = outputFBO;
	}

	void dropTargets()
	{
		if( outputFBO )
			glDeleteFramebuffers( 1, &outputFBO );
		if( outputTexture )
			glDeleteTextures( 1, &outputTexture );
		if( sourceTexture )
			glDeleteTextures( 1, &sourceTexture );
		outputFBO = outputTexture = sourceTexture = 0;
	}

	bool begin( int w, int h )
	{
		width  = w;
		height = h;
		FFGLViewportStruct viewport = {};
		viewport.width              = static_cast< FFUInt32 >( width );
		viewport.height             = static_cast< FFUInt32 >( height );
		if( plugin.InitGL( &viewport ) != FF_SUCCESS )
		{
			std::fprintf( stderr, "InitGL failed -- see the diagnostics log for which shader\n" );
			return false;
		}
		makeTargets();
		return true;
	}

	/// What a host does when the clip or the composition changes size: hand
	/// the SAME instance a differently sized input. No DeInitGL.
	void resize( int w, int h )
	{
		dropTargets();
		width  = w;
		height = h;
		makeTargets();
	}

	bool renderAt( int frame )
	{
		//The cloth reads no clock; the time is what tells a repeat draw of an
		//instant from a new one, so it is sent the way a host sends it, once
		//before every draw, the same for every draw of the instant.
		bool ok = true;
		for( int draw = 0; draw < std::max( 1, repeat ); ++draw )
		{
			if( sendTime )
				plugin.SetTime( static_cast< double >( frame ) / 60.0 * hostUnit );
			glBindFramebuffer( GL_FRAMEBUFFER, outputFBO );
			glViewport( 0, 0, width, height );
			glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
			glClear( GL_COLOR_BUFFER_BIT );
			if( beforeProcess )
				beforeProcess();
			const bool drew = plugin.ProcessOpenGL( &process ) == FF_SUCCESS;
			if( afterProcess )
				afterProcess();
			if( !drew )
				std::fprintf( stderr, "ProcessOpenGL failed on frame %d\n", frame );
			ok = ok && drew;
		}
		return ok;
	}

	/// Render one frame of 8-bit `pixels` (top row first).
	bool render( int frame, const Image& pixels )
	{
		const Image flipped = flipRows( pixels, width, height );
		glBindTexture( GL_TEXTURE_2D, sourceTexture );
		glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, flipped.data() );
		glBindTexture( GL_TEXTURE_2D, 0 );
		return renderAt( frame );
	}

	/// The output, top row first, 8-bit.
	Image readBack()
	{
		Image pixels( static_cast< size_t >( width ) * height * 4 );
		glBindFramebuffer( GL_FRAMEBUFFER, outputFBO );
		glPixelStorei( GL_PACK_ALIGNMENT, 1 );
		glReadPixels( 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data() );
		return flipRows( pixels, width, height );
	}

	void end()
	{
		plugin.DeInitGL();
		dropTargets();
	}
};

//---------------------------------------------------------------------------
// The baseline every GL check starts from: 160 ends, Picks Auto, square
// crossings, Max Float 6; the default warp, six shuttles from the clip, tone
// picks the structure; Thread Shading OFF (a crossing is then exactly its
// top thread's colour), the whole cloth in view, fully in. Each check then
// moves the one or two things it is about.
//---------------------------------------------------------------------------
using Settings = std::vector< std::pair< const char*, float > >;

void baseline( Jacquard& p )
{
	set( p, "Ends", 160.0f );
	set( p, "Picks", 0.0f );
	set( p, "Thread Aspect", 0.5f );
	set( p, "Max Float", 6.0f );
	set( p, "Shuttles", 6.0f );
	set( p, "Palette", static_cast< float >( palette::kClip ) );
	set( p, "Structure", static_cast< float >( weave::kModeAuto ) );
	set( p, "Thread Shading", 0.0f );
	set( p, "Zoom", 0.0f );
	set( p, "Mix", 1.0f );
}

bool prepare( Session& session, const Settings& settings, int perturb, int structure, int width, int height )
{
	baseline( session.plugin );
	for( const auto& s : settings )
		if( !set( session.plugin, s.first, s.second ) )
			return false;
	session.plugin.SetPerturbForTest( perturb );
	session.plugin.SetStructureForTest( structure );
	return session.begin( width, height );
}

struct Still
{
	Image picture;
	loom::Cloth cloth;
	std::vector< palette::Colour > shuttles;
	palette::Colour warp;
};

/// Render `frames` frames of one still image through a fresh instance and
/// read the last one back, with the cloth as woven.
bool renderStill( int width, int height, const Settings& settings, const Image& source, int perturb, Still& out, int structure = -1,
                  int frames = 3 )
{
	Session session;
	if( !prepare( session, settings, perturb, structure, width, height ) )
		return false;
	for( int frame = 0; frame < frames; ++frame )
		if( !session.render( frame, source ) )
		{
			session.end();
			return false;
		}
	out.picture  = session.readBack();
	out.cloth    = session.plugin.ClothForTest();
	out.shuttles = session.plugin.ShuttlesForTest();
	out.warp     = session.plugin.WarpForTest();
	session.end();
	return true;
}

const char* verdict( bool ok )
{
	return ok ? "ok" : "FAILED";
}

//---------------------------------------------------------------------------
// Reading the cloth out of the picture.
//
// A crossing (i, j) covers x in [ i W / E, ( i + 1 ) W / E ), and the pixel
// read for it is the one whose centre is nearest the crossing's centre. With
// Zoom 1 and at least 2 pixels a crossing, that pixel's centre is at least a
// quarter of a crossing inside it, far past any float rounding in the
// shader's ( p + 0.5 ) E / W.
//---------------------------------------------------------------------------
int centrePixel( int index, int count, int pixels )
{
	return static_cast< int >( std::floor( ( index + 0.5 ) * pixels / static_cast< double >( count ) ) );
}

const unsigned char* pixelAt( const Image& image, int width, int x, int y )
{
	return image.data() + ( static_cast< size_t >( y ) * width + x ) * 4;
}

/// A linear colour as the render writes it: sRGB-encoded, 8 bits.
void expectedBytes( const palette::Colour& c, int* out )
{
	out[ 0 ] = static_cast< int >( std::lround( palette::ToEncoded( c.r ) * 255.0f ) );
	out[ 1 ] = static_cast< int >( std::lround( palette::ToEncoded( c.g ) * 255.0f ) );
	out[ 2 ] = static_cast< int >( std::lround( palette::ToEncoded( c.b ) * 255.0f ) );
}

/// Within one 8-bit step per channel: the shader encodes in float and the
/// harness in float with a different pow, and a value within float error of
/// a rounding boundary may land either side of it. Nothing more.
bool within1( const unsigned char* p, const int* want )
{
	for( int ch = 0; ch < 3; ++ch )
		if( std::abs( static_cast< int >( p[ ch ] ) - want[ ch ] ) > 1 )
			return false;
	return true;
}

/// The grid a picture shows, by classifying each crossing's centre pixel as
/// the warp colour or not. Only meaningful when no shuttle is within a step
/// of the warp colour; `ambiguous` says when one is.
std::vector< uint8_t > liftFromPicture( const Still& s, int width, int height, bool& ambiguous )
{
	const int E = s.cloth.ends, P = s.cloth.picks;
	int warp[ 3 ];
	expectedBytes( s.warp, warp );
	ambiguous = false;
	for( const palette::Colour& c : s.shuttles )
	{
		int b[ 3 ];
		expectedBytes( c, b );
		int d = 0;
		for( int ch = 0; ch < 3; ++ch )
			d = std::max( d, std::abs( b[ ch ] - warp[ ch ] ) );
		if( d <= 2 )
			ambiguous = true;
	}
	std::vector< uint8_t > lift( static_cast< size_t >( E ) * P );
	for( int j = 0; j < P; ++j )
		for( int i = 0; i < E; ++i )
			lift[ static_cast< size_t >( j ) * E + i ] =
				within1( pixelAt( s.picture, width, centrePixel( i, E, width ), centrePixel( j, P, height ) ), warp ) ? 1 : 0;
	return lift;
}

/// The longest run of equal values along any row and any column.
void longestFloats( const std::vector< uint8_t >& lift, int E, int P, int& alongPick, int& alongEnd )
{
	alongPick = alongEnd = 0;
	for( int j = 0; j < P; ++j )
	{
		int run = 0;
		for( int i = 0; i < E; ++i )
		{
			run       = ( i > 0 && lift[ static_cast< size_t >( j ) * E + i ] == lift[ static_cast< size_t >( j ) * E + i - 1 ] ) ? run + 1 : 1;
			alongPick = std::max( alongPick, run );
		}
	}
	for( int i = 0; i < E; ++i )
	{
		int run = 0;
		for( int j = 0; j < P; ++j )
		{
			run      = ( j > 0 && lift[ static_cast< size_t >( j ) * E + i ] == lift[ static_cast< size_t >( j - 1 ) * E + i ] ) ? run + 1 : 1;
			alongEnd = std::max( alongEnd, run );
		}
	}
}

//---------------------------------------------------------------------------
// --optimal
//
// No GL. The loom weaves small random pictures -- 4 to 13 ends, 8 picks,
// 2 to 8 shuttles, Max Float 2 to 6, every structure mode, a random warp --
// and then a second frame of each with a quarter of its crossings changed,
// which remembers the first (so its tables carry the memory terms), and
// hands every pick's cost table and answer to the check as woven, with the
// forbidden crossings the real column runs produced. For each pick an
// exhaustive search tries every shuttle and every one of the 2^n patterns,
// keeps those that obey the float limit and the forbidden crossings, and
// finds the minimum by summing the table: nothing shared with the
// programme's recursion. Costs are integers, so EQUAL is the claim.
//
// Then 200 tables of arbitrary integer costs, with forbidden crossings drawn
// from a random valid pick above, so the programme is also tried on costs
// the loom would never build.
//
// Negative control: the greedy weaver must cost more than the optimum (or
// break a constraint) on at least one pick.
//---------------------------------------------------------------------------
int64_t exhaustive( const encoder::RowTable& table, bool& any )
{
	const int n = table.n;
	int64_t best = encoder::kInfinite;
	any          = false;
	for( int c = 0; c < table.colours; ++c )
		for( uint32_t mask = 0; mask < ( 1u << n ); ++mask )
		{
			bool ok = true;
			int run = 0;
			int64_t cost = 0;
			for( int i = 0; i < n && ok; ++i )
			{
				const int x = ( mask >> i ) & 1u;
				if( table.forbidden[ static_cast< size_t >( i ) ] == x )
					ok = false;
				run = ( i > 0 && x == static_cast< int >( ( mask >> ( i - 1 ) ) & 1u ) ) ? run + 1 : 1;
				if( table.maxFloat > 0 && run > table.maxFloat )
					ok = false;
				cost += table.cost[ ( static_cast< size_t >( c ) * n + i ) * 2 + x ];
			}
			if( ok )
			{
				any  = true;
				best = std::min( best, cost );
			}
		}
	return best;
}

struct OptimalTally
{
	int rows = 0, exact = 0, infeasible = 0, invalidAnswers = 0, greedyWorse = 0, greedyRows = 0;
	long long programmes = 0;
};

void judgeRow( const encoder::RowTable& table, const encoder::RowResult& result, OptimalTally& tally, bool greedyAnswer )
{
	bool any               = false;
	const int64_t optimum  = exhaustive( table, any );
	bool valid             = false;
	const int64_t realised = result.x.empty() ? encoder::kInfinite : encoder::RowCost( table, result.colour, result.x.data(), valid );
	++tally.rows;
	tally.programmes += result.programmesRun;
	if( !any )
		++tally.infeasible;
	if( !valid || realised != result.cost )
		++tally.invalidAnswers;
	if( valid && realised == optimum && result.cost == optimum )
		++tally.exact;
	if( greedyAnswer && ( !valid || realised > optimum ) )
		++tally.greedyWorse;
}

int runOptimal( int perturb = 0, bool quiet = false )
{
	OptimalTally woven, arbitrary;

	//1. As the loom weaves them.
	for( int trial = 0; trial < 60; ++trial )
	{
		const uint32_t seed = 5000u + static_cast< uint32_t >( trial );
		const int ends      = 4 + static_cast< int >( weave::Hash( seed, 1u, 0u ) % 10u );//4..13
		const int picks     = 8;
		const int K         = 2 + static_cast< int >( weave::Hash( seed, 2u, 0u ) % 7u );//2..8
		const int M         = 2 + static_cast< int >( weave::Hash( seed, 3u, 0u ) % 5u );//2..6

		std::vector< float > means( static_cast< size_t >( ends ) * picks * 4 );
		for( size_t k = 0; k < means.size(); ++k )
			means[ k ] = static_cast< float >( weave::Hash( seed, 4u, static_cast< uint32_t >( k ) ) % 1001u ) / 1000.0f;
		std::vector< palette::Colour > shuttles( static_cast< size_t >( K ) );
		for( int c = 0; c < K; ++c )
			for( int ch = 0; ch < 3; ++ch )
				( &shuttles[ static_cast< size_t >( c ) ].r )[ ch ] =
					static_cast< float >( weave::Hash( seed, 5u, static_cast< uint32_t >( c * 3 + ch ) ) % 1001u ) / 1000.0f;

		loom::Settings s;
		s.ends         = ends;
		s.picks        = picks;
		s.warp         = palette::Colour{ static_cast< float >( weave::Hash( seed, 6u, 0u ) % 1001u ) / 1000.0f,
                                  static_cast< float >( weave::Hash( seed, 6u, 1u ) % 1001u ) / 1000.0f,
                                  static_cast< float >( weave::Hash( seed, 6u, 2u ) % 1001u ) / 1000.0f };
		s.shuttles     = shuttles.data();
		s.shuttleCount = K;
		s.maxFloat     = M;
		s.mode         = static_cast< int >( weave::Hash( seed, 7u, 0u ) % static_cast< uint32_t >( weave::kModeCount ) );
		s.perturb      = perturb;
		s.observe      = [ & ]( int, const encoder::RowTable& table, const encoder::RowResult& result ) {
            judgeRow( table, result, woven, ( perturb & weave::kPerturbGreedy ) != 0 );
		};
		loom::Cloth cloth;
		loom::Weave( means.data(), s, cloth );

		//A second frame, a quarter of its crossings changed, that REMEMBERS
		//the first: its tables carry the memory terms as well.
		std::vector< float > next = means;
		for( size_t k = 0; k < next.size(); ++k )
			if( weave::Hash( seed, 9u, static_cast< uint32_t >( k / 4 ) ) % 4u == 0 )
				next[ k ] = static_cast< float >( weave::Hash( seed, 10u, static_cast< uint32_t >( k ) ) % 1001u ) / 1000.0f;
		loom::Cloth second;
		loom::Weave( next.data(), s, second, &cloth );

		//The same picture through the greedy weaver, for the negative
		//control's own count, independent of `perturb`.
		if( perturb == 0 )
		{
			s.perturb = weave::kPerturbGreedy;
			s.observe = [ & ]( int, const encoder::RowTable& table, const encoder::RowResult& result ) {
				bool any = false, valid = false;
				const int64_t optimum = exhaustive( table, any );
				const int64_t cost    = encoder::RowCost( table, result.colour, result.x.data(), valid );
				++woven.greedyRows;
				if( !valid || cost > optimum )
					++woven.greedyWorse;
			};
			loom::Weave( means.data(), s, cloth );
		}
	}

	//2. Arbitrary integer tables.
	for( int trial = 0; trial < 200; ++trial )
	{
		const uint32_t seed = 9000u + static_cast< uint32_t >( trial );
		const int n         = 3 + static_cast< int >( weave::Hash( seed, 1u, 1u ) % 11u );//3..13
		const int K         = 1 + static_cast< int >( weave::Hash( seed, 2u, 1u ) % 8u ); //1..8
		const int M         = 1 + static_cast< int >( weave::Hash( seed, 3u, 1u ) % 6u ); //1..6
		encoder::RowTable table;
		table.Resize( n, K, M );
		for( size_t k = 0; k < table.cost.size(); ++k )
			table.cost[ k ] = static_cast< int64_t >( weave::Hash( seed, 4u, static_cast< uint32_t >( k ) ) % 100000u );
		//A valid pick above: random runs of at most M. Some of its crossings
		//have run M picks down their end already, and are forbidden that value.
		int value = static_cast< int >( weave::Hash( seed, 5u, 0u ) & 1u ), run = 0;
		for( int i = 0; i < n; ++i )
		{
			const bool flip = run >= M || ( weave::Hash( seed, 6u, static_cast< uint32_t >( i ) ) % 3u ) == 0;
			if( flip && i > 0 )
			{
				value = 1 - value;
				run   = 0;
			}
			++run;
			if( ( weave::Hash( seed, 7u, static_cast< uint32_t >( i ) ) % 3u ) == 0 )
				table.forbidden[ static_cast< size_t >( i ) ] = static_cast< int8_t >( value );
		}
		std::vector< uint8_t > preferred( static_cast< size_t >( K ) * n );
		for( size_t k = 0; k < preferred.size(); ++k )
			preferred[ k ] = static_cast< uint8_t >( weave::Hash( seed, 8u, static_cast< uint32_t >( k ) ) & 1u );
		const bool greedy = ( perturb & weave::kPerturbGreedy ) != 0;
		judgeRow( table, encoder::SolveRow( table, greedy, preferred.data() ), arbitrary, greedy );
	}

	const bool wovenOk     = woven.exact == woven.rows && woven.infeasible == 0 && woven.invalidAnswers == 0;
	const bool arbitraryOk = arbitrary.exact == arbitrary.rows && arbitrary.infeasible == 0 && arbitrary.invalidAnswers == 0;
	if( !quiet )
	{
		std::printf( "optimal, as woven: %d picks (60 random cloths and a remembering second frame of each, 4-13 ends, 2-8 shuttles, Max Float 2-6, all modes): "
		             "%d equal the exhaustive search exactly, %d infeasible, %d answers invalid; %.2f colour programmes a pick  %s\n",
		             woven.rows, woven.exact, woven.infeasible, woven.invalidAnswers,
		             woven.rows ? static_cast< double >( woven.programmes ) / woven.rows : 0.0, verdict( wovenOk ) );
		std::printf( "optimal, arbitrary costs: %d tables (3-13 crossings, 1-8 colours, Max Float 1-6, forbidden crossings from a valid pick): "
		             "%d exact, %d infeasible, %d invalid  %s\n",
		             arbitrary.rows, arbitrary.exact, arbitrary.infeasible, arbitrary.invalidAnswers, verdict( arbitraryOk ) );
		if( perturb == 0 )
			std::printf( "optimal: the greedy weaver is worse than the optimum on %d of %d woven picks\n", woven.greedyWorse, woven.greedyRows );
		std::printf( "%s\n", wovenOk && arbitraryOk ? "optimal: every pick is exactly optimal and every table was feasible" : "optimal: FAILURES" );
	}
	return ( wovenOk ? 0 : 1 ) + ( arbitraryOk ? 0 : 1 );
}

//---------------------------------------------------------------------------
// --floats
//
// No warp float and no weft float longer than Max Float, counted two ways:
// on the woven grid the plugin reports, for every structure mode on the
// card, a random picture and the two flat extremes, at Max Float 2, 4 and 6;
// and on the PICTURE, by classifying each crossing's centre pixel as the
// warp colour or not, with a mid-grey warp that no Bright shuttle is near.
// Plus: no pick was ever infeasible.
//
// Negative control: the float constraint dropped. The flat black and flat
// white fields are one unbroken solid, and must float the whole width.
//---------------------------------------------------------------------------
int runFloats( int width, int height, int perturb = 0, bool quiet = false )
{
	int failures = 0;
	struct Source
	{
		const char* name;
		Image image;
	};
	const Source sources[] = {
		{ "card", buildCard( width, height, 0 ) },
		{ "noise", buildNoise( width, height, 17u ) },
		{ "black", buildFlat( width, height, 0, 0, 0 ) },
		{ "white", buildFlat( width, height, 255, 255, 255 ) },
	};
	int worstPick = 0, worstEnd = 0, cases = 0, pictureCases = 0, infeasible = 0;
	for( int mode = 0; mode < weave::kModeCount; ++mode )
		for( const Source& source : sources )
			for( int M : { 2, 4, 6 } )
			{
				//The grid, with the clip's own shuttles.
				Still still;
				if( !renderStill( width, height, { { "Structure", static_cast< float >( mode ) }, { "Max Float", static_cast< float >( M ) } },
				                  source.image, perturb, still ) )
					return failures + 1;
				int alongPick, alongEnd;
				longestFloats( still.cloth.lift, still.cloth.ends, still.cloth.picks, alongPick, alongEnd );
				infeasible += still.cloth.infeasiblePicks;
				bool ok = alongPick <= M && alongEnd <= M && still.cloth.infeasiblePicks == 0;
				++cases;

				//The picture, with a warp no shuttle is near.
				Still shown;
				if( !renderStill( width, height,
				                  { { "Structure", static_cast< float >( mode ) }, { "Max Float", static_cast< float >( M ) },
				                    { "Palette", static_cast< float >( palette::kBright ) }, { "Shuttles", 8.0f },
				                    { "Warp Colour", 0.5f }, { "Warp_Green", 0.5f }, { "Warp_Blue", 0.5f } },
				                  source.image, perturb, shown ) )
					return failures + 1;
				bool ambiguous = false;
				const std::vector< uint8_t > seen = liftFromPicture( shown, width, height, ambiguous );
				int seenPick, seenEnd;
				longestFloats( seen, shown.cloth.ends, shown.cloth.picks, seenPick, seenEnd );
				const bool agrees = seen == shown.cloth.lift;
				ok = ok && !ambiguous && agrees && seenPick <= M && seenEnd <= M;
				++pictureCases;

				worstPick = std::max( { worstPick, alongPick, seenPick } );
				worstEnd  = std::max( { worstEnd, alongEnd, seenEnd } );
				if( !ok )
				{
					++failures;
					if( !quiet )
						std::printf( "floats %-12s %-6s Max Float %d: grid %d across / %d down, picture %d / %d%s%s, %d infeasible picks  FAILED\n",
						             weave::ModeName( mode ), source.name, M, alongPick, alongEnd, seenPick, seenEnd,
						             agrees ? "" : " (picture disagrees with the grid)", ambiguous ? " (ambiguous warp)" : "",
						             still.cloth.infeasiblePicks );
				}
			}
	if( !quiet )
		std::printf( "floats: %d cloths on the grid and %d read from the picture (4 modes x card, noise, black, white x Max Float 2, 4, 6): "
		             "longest weft float %d, longest warp float %d, %d infeasible picks, %d over the limit  %s\n",
		             cases, pictureCases, worstPick, worstEnd, infeasible, failures, verdict( failures == 0 ) );
	return failures;
}

//---------------------------------------------------------------------------
// --coverage
//
// Every structure but the two solids, forced over the whole cloth, on a flat
// mid-grey, read from the PICTURE: over a square of 60 x 60 crossings from
// the top-left (60 is a whole number of repeats of 2, 3, 4 and 5), the
// fraction of crossings that do not show the warp colour. EXACT: the count
// is an integer, and the stated ratio times 3600 is an integer for every
// structure. Max Float 8, above every structure's own longest float (4), so
// no tie is needed and none may appear.
//
// The solids have no ratio of their own once they are tied: their line
// states the tie density, which the float limit bounds from below.
//
// Negative control: every twill one warp crossing heavier per repeat.
//---------------------------------------------------------------------------
int runCoverage( int width, int height, int perturb = 0, bool quiet = false )
{
	constexpr int kSquare = 60;
	int failures          = 0;
	const Image grey      = buildFlat( width, height, 128, 128, 128 );
	for( int s = 0; s < weave::kStructureCount; ++s )
	{
		Still still;
		if( !renderStill( width, height,
		                  { { "Max Float", 8.0f }, { "Palette", static_cast< float >( palette::kMono ) }, { "Shuttles", 2.0f },
		                    { "Warp Colour", 0.85f }, { "Warp_Green", 0.2f }, { "Warp_Blue", 0.2f } },
		                  grey, perturb, still, s ) )
			return failures + 1;
		bool ambiguous = false;
		const std::vector< uint8_t > seen = liftFromPicture( still, width, height, ambiguous );
		const int E = still.cloth.ends, P = still.cloth.picks;
		if( E < kSquare || P < kSquare )
		{
			std::printf( "coverage: the grid is %d x %d, under %d x %d  FAILED\n", E, P, kSquare, kSquare );
			return failures + 1;
		}
		int weft = 0;
		for( int j = 0; j < kSquare; ++j )
			for( int i = 0; i < kSquare; ++i )
				weft += seen[ static_cast< size_t >( j ) * E + i ] ? 0 : 1;
		int num, den;
		weave::Coverage( s, num, den );
		const bool solid = s == weave::kWarpSolid || s == weave::kWeftSolid;
		bool ok          = !ambiguous && seen == still.cloth.lift;
		if( solid )
		{
			//Tied: every run of 9 crossings has a tie, so at least
			//floor( 60 / 9 ) = 6 a line; report the density.
			const int ties = s == weave::kWeftSolid ? kSquare * kSquare - weft : weft;
			ok             = ok && ties >= kSquare * ( kSquare / 9 );
			if( !quiet )
				std::printf( "coverage %-10s: %4d of %d crossings tied (%.4f; one per 9 would be %.4f)  %s\n", weave::StructureName( s ), ties,
				             kSquare * kSquare, ties / 3600.0, 1.0 / 9.0, verdict( ok ) );
		}
		else
		{
			const int want = kSquare * kSquare * num / den;
			ok             = ok && weft == want;
			if( !quiet )
				std::printf( "coverage %-10s: %4d of %d crossings weft = %.4f, stated %d/%d = %.4f  %s\n", weave::StructureName( s ), weft,
				             kSquare * kSquare, weft / 3600.0, num, den, static_cast< double >( num ) / den, verdict( ok ) );
		}
		if( !ok )
			++failures;
	}
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "coverage: every structure shows exactly its stated weft ratio" : "coverage: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --twill
//
// A twill forced over a flat field, read from the PICTURE as a binary field
// (warp colour or not) per pixel, over a central crop of at most 256 x 256.
// The normalised autocorrelation is computed at every lag with 0 <= dy <= L
// and |dx| <= L, L = three crossings; the peak's nearest lag to the origin
// is the diagonal. A twill steps one end per pick, so that lag must be
// EXACTLY ( -end width, +pick height ) in pixels -- down one pick, left one
// end -- and the diagonal's angle atan( pick height / end width ).
//
// Exact, because the checks choose rasters where a crossing is a whole
// number of pixels (Ends 160 across 1280 or 320; Picks from the aspect), so
// the pattern translates exactly by its lag. At a fractional crossing size
// the peak would land on the nearest pixel lag instead, and this check
// would say so rather than pass.
//
// Negative control: twills that do not step (warp ribs): the nearest peak is
// straight down, at 90 degrees.
//---------------------------------------------------------------------------
int runTwill( int width, int height, int perturb = 0, bool quiet = false )
{
	int failures     = 0;
	const Image grey = buildFlat( width, height, 128, 128, 128 );
	struct Case
	{
		int structure;
		float aspectParam;
	};
	const Case cases[] = { { weave::kTwill22, 0.5f }, { weave::kTwill31, 0.5f }, { weave::kTwill21, 0.5f }, { weave::kTwill13, 1.0f },
		                   { weave::kTwill12, 0.0f } };
	for( const Case& c : cases )
	{
		Still still;
		if( !renderStill( width, height,
		                  { { "Thread Aspect", c.aspectParam }, { "Max Float", 8.0f }, { "Palette", static_cast< float >( palette::kMono ) },
		                    { "Shuttles", 2.0f }, { "Warp Colour", 0.85f }, { "Warp_Green", 0.2f }, { "Warp_Blue", 0.2f } },
		                  grey, perturb, still, c.structure ) )
			return failures + 1;
		const int E = still.cloth.ends, P = still.cloth.picks;
		const bool whole = width % E == 0 && height % P == 0;
		const int cw = width / E, ch = height / P;

		int warp[ 3 ];
		expectedBytes( still.warp, warp );
		const int side = std::min( { 256, width, height } );
		const int x0 = ( width - side ) / 2, y0 = ( height - side ) / 2;
		std::vector< float > field( static_cast< size_t >( side ) * side );
		double mean = 0.0;
		for( int y = 0; y < side; ++y )
			for( int x = 0; x < side; ++x )
			{
				const float v = within1( pixelAt( still.picture, width, x0 + x, y0 + y ), warp ) ? 1.0f : -1.0f;
				field[ static_cast< size_t >( y ) * side + x ] = v;
				mean += v;
			}
		mean /= static_cast< double >( field.size() );
		for( float& v : field )
			v -= static_cast< float >( mean );

		const int L = 3 * std::max( cw, ch );
		double peak = -2.0;
		std::vector< std::pair< int, int > > lags;
		std::map< std::pair< int, int >, double > correlation;
		for( int dy = 0; dy <= L; ++dy )
			for( int dx = -L; dx <= L; ++dx )
			{
				if( dy == 0 && dx <= 0 )
					continue;//the origin, and the half-plane's mirror
				double sab = 0.0, saa = 0.0, sbb = 0.0;
				for( int y = 0; y + dy < side; ++y )
					for( int x = std::max( 0, -dx ); x < side && x + dx < side; ++x )
					{
						const double a = field[ static_cast< size_t >( y ) * side + x ];
						const double b = field[ static_cast< size_t >( y + dy ) * side + x + dx ];
						sab += a * b;
						saa += a * a;
						sbb += b * b;
					}
				const double r = sab / std::sqrt( std::max( saa * sbb, 1e-30 ) );
				correlation[ { dx, dy } ] = r;
				peak = std::max( peak, r );
			}
		//The nearest lag at the peak (within a part in a million of it: the
		//edge-cropped sums differ in the last bits between lags).
		int bestDx = 0, bestDy = 0;
		double bestNorm = 1e9;
		for( const auto& entry : correlation )
			if( entry.second >= peak - 1e-6 )
			{
				const double norm = std::hypot( entry.first.first, entry.first.second );
				if( norm < bestNorm - 1e-9 )
				{
					bestNorm = norm;
					bestDx   = entry.first.first;
					bestDy   = entry.first.second;
				}
			}
		const double measured = std::atan2( static_cast< double >( bestDy ), static_cast< double >( -bestDx ) ) * 180.0 / 3.14159265358979323846;
		const double stated   = std::atan2( static_cast< double >( height ) / P, static_cast< double >( width ) / E ) * 180.0 / 3.14159265358979323846;
		const bool ok         = whole && bestDx == -cw && bestDy == ch;
		if( !quiet )
			std::printf( "twill %s, crossings %d x %d px: peak %.4f at lag (%d, %d) px, diagonal %.2f deg; stated atan( %d / %d ) = %.2f deg  %s\n",
			             weave::StructureName( c.structure ), cw, ch, peak, bestDx, bestDy, measured, ch, cw, stated,
			             whole ? verdict( ok ) : "FAILED (not a whole-pixel crossing)" );
		if( !ok )
			++failures;
	}
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "twill: every twill's diagonal runs at atan( pick height / end width )" : "twill: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --shuttle
//
// Every pick shows ONE weft colour, and it is a shuttle's. On the card and
// on a random picture, the clip's own six shuttles and the Bright eight, read
// from the PICTURE at each crossing's centre pixel:
//
//   - every crossing is either the warp colour or the colour of the pick's
//     shuttle, and which one agrees with the grid the plugin reports;
//   - independently of the grid: the crossings of a pick that are not the
//     warp colour are all ONE colour (to one 8-bit step), and that colour is
//     one of the loaded shuttles.
//
// Negative control: odd ends drawn in the next shuttle's colour.
//---------------------------------------------------------------------------
int runShuttle( int width, int height, int perturb = 0, bool quiet = false )
{
	int failures = 0;
	struct Case
	{
		const char* name;
		Image image;
		int source;
		int shuttles;
	};
	const Case cases[] = {
		{ "card, Clip x6", buildCard( width, height, 0 ), palette::kClip, 6 },
		{ "noise, Clip x8", buildNoise( width, height, 3u ), palette::kClip, 8 },
		{ "card, Bright x8", buildCard( width, height, 0 ), palette::kBright, 8 },
		{ "card, Heritage x3", buildCard( width, height, 0 ), palette::kHeritage, 3 },
	};
	for( const Case& c : cases )
	{
		Still still;
		if( !renderStill( width, height, { { "Palette", static_cast< float >( c.source ) }, { "Shuttles", static_cast< float >( c.shuttles ) } },
		                  c.image, perturb, still ) )
			return failures + 1;
		const int E = still.cloth.ends, P = still.cloth.picks;
		int warp[ 3 ];
		expectedBytes( still.warp, warp );
		std::vector< std::array< int, 3 > > shuttleBytes;
		for( const palette::Colour& s : still.shuttles )
		{
			std::array< int, 3 > b;
			expectedBytes( s, b.data() );
			shuttleBytes.push_back( b );
		}
		int wrong = 0, multiColourPicks = 0, offPalettePicks = 0, weftCrossings = 0;
		std::set< int > coloursUsed;
		for( int j = 0; j < P; ++j )
		{
			const int y = centrePixel( j, P, height );
			const std::array< int, 3 >& mine = shuttleBytes[ still.cloth.weft[ static_cast< size_t >( j ) ] ];
			std::vector< std::array< int, 3 > > distinct;
			for( int i = 0; i < E; ++i )
			{
				const unsigned char* p = pixelAt( still.picture, width, centrePixel( i, E, width ), y );
				const bool lifted      = still.cloth.lift[ static_cast< size_t >( j ) * E + i ] != 0;
				if( !within1( p, lifted ? warp : mine.data() ) )
					++wrong;
				if( within1( p, warp ) )
					continue;
				++weftCrossings;
				bool seen = false;
				for( const auto& d : distinct )
					seen = seen || within1( p, d.data() );
				if( !seen )
					distinct.push_back( { p[ 0 ], p[ 1 ], p[ 2 ] } );
			}
			if( distinct.size() > 1 )
				++multiColourPicks;
			if( distinct.size() == 1 )
			{
				int which = -1;
				for( size_t k = 0; k < shuttleBytes.size(); ++k )
				{
					const unsigned char q[ 3 ] = { static_cast< unsigned char >( distinct[ 0 ][ 0 ] ), static_cast< unsigned char >( distinct[ 0 ][ 1 ] ),
						                           static_cast< unsigned char >( distinct[ 0 ][ 2 ] ) };
					if( within1( q, shuttleBytes[ k ].data() ) )
						which = static_cast< int >( k );
				}
				if( which < 0 )
					++offPalettePicks;
				else
					coloursUsed.insert( which );
			}
		}
		const bool ok = wrong == 0 && multiColourPicks == 0 && offPalettePicks == 0 && weftCrossings > 0;
		if( !quiet )
			std::printf( "shuttle %-18s: %d picks, %d weft crossings; %d crossings not the colour the grid says, %d picks with two weft colours, "
			             "%d off the shuttles; %zu of %zu shuttles used  %s\n",
			             c.name, P, weftCrossings, wrong, multiColourPicks, offPalettePicks, coloursUsed.size(), shuttleBytes.size(), verdict( ok ) );
		if( !ok )
			++failures;
	}
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "shuttle: every pick is one weft colour, from the shuttles loaded" : "shuttle: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --distance
//
// From across the room the cloth is the picture. The rendered frame and the
// source are each reduced to blocks of 8 x 8 crossings, in linear light (a
// distance does that optically), and compared on the sRGB encoding of the
// block means. The claim is comparative, so it needs no fitted tolerance:
// the cloth must be nearer the picture than the best picture-free cloth, a
// single colour everywhere -- the frame's own mean, which is the constant
// that minimises the linear error.
//
// Run at the defaults (Thread Shading 1, lit thread with its gaps and dips)
// and with the shading off.
//
// Negative control: each pick's weft swapped for another shuttle after the
// weave, so the colour the loom chose is no longer the colour shown.
//---------------------------------------------------------------------------
int runDistance( int width, int height, int perturb = 0, bool quiet = false )
{
	int failures = 0;
	const Image card = buildCard( width, height, 0 );
	for( float shading : { 1.0f, 0.0f } )
	{
		Still still;
		if( !renderStill( width, height, { { "Thread Shading", shading } }, card, perturb, still ) )
			return failures + 1;
		const int E = still.cloth.ends, P = still.cloth.picks;
		constexpr int kBlock = 8;
		const int bx = E / kBlock, by = P / kBlock;
		std::vector< double > woven( static_cast< size_t >( bx ) * by * 3, 0.0 ), source( woven.size(), 0.0 );
		std::vector< double > count( static_cast< size_t >( bx ) * by, 0.0 );
		double meanSource[ 3 ] = { 0, 0, 0 };
		double pixels          = 0.0;
		for( int y = 0; y < height; ++y )
			for( int x = 0; x < width; ++x )
			{
				const int i = static_cast< int >( ( x + 0.5 ) * E / width ) / kBlock;
				const int j = static_cast< int >( ( y + 0.5 ) * P / height ) / kBlock;
				const unsigned char* w = pixelAt( still.picture, width, x, y );
				const unsigned char* s = pixelAt( card, width, x, y );
				for( int ch = 0; ch < 3; ++ch )
					meanSource[ ch ] += palette::ToLinear( s[ ch ] / 255.0f );
				pixels += 1.0;
				if( i >= bx || j >= by )
					continue;
				const size_t b = static_cast< size_t >( j ) * bx + i;
				for( int ch = 0; ch < 3; ++ch )
				{
					woven[ b * 3 + ch ] += palette::ToLinear( w[ ch ] / 255.0f );
					source[ b * 3 + ch ] += palette::ToLinear( s[ ch ] / 255.0f );
				}
				count[ b ] += 1.0;
			}
		double errWoven = 0.0, errFlat = 0.0;
		for( size_t b = 0; b < count.size(); ++b )
			for( int ch = 0; ch < 3; ++ch )
			{
				const double sv = palette::ToEncoded( static_cast< float >( source[ b * 3 + ch ] / count[ b ] ) );
				const double wv = palette::ToEncoded( static_cast< float >( woven[ b * 3 + ch ] / count[ b ] ) );
				const double fv = palette::ToEncoded( static_cast< float >( meanSource[ ch ] / pixels ) );
				errWoven += ( wv - sv ) * ( wv - sv );
				errFlat += ( fv - sv ) * ( fv - sv );
			}
		const double n    = static_cast< double >( count.size() ) * 3.0;
		const double rmsW = std::sqrt( errWoven / n ), rmsF = std::sqrt( errFlat / n );
		const bool ok     = rmsW < rmsF;
		if( !quiet )
			std::printf( "distance, Thread Shading %.0f: %d x %d blocks of 8 x 8 crossings, RMS error on the encoding %.4f; the frame's mean colour "
			             "everywhere %.4f; ratio %.3f  %s\n",
			             shading, bx, by, rmsW, rmsF, rmsW / rmsF, verdict( ok ) );
		if( !ok )
			++failures;
	}
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "distance: from a distance the cloth is nearer the picture than any single colour" : "distance: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --resize
//
// Two things persist across frames, both on the CPU and neither the size
// of the raster: the shuttles (the clip's k-means, warm-started) and the
// loom's memory of its last frame (the grid's lifts, shuttles and
// structures). Six frames of the card at the raster given, then the SAME
// instance handed a differently sized input, as a host does: the k-means
// must start from the shuttles it had, bit for bit, and must not have cold-
// started again; and since the grid (160 ends, Picks Auto at 16:9) is the
// same, the loom must have remembered. Then back.
//
// Negative control: shuttles and loom that forget themselves on a resize.
//---------------------------------------------------------------------------
int runResize( int width, int height, int perturb = 0, bool quiet = false )
{
	Session session;
	if( !prepare( session, {}, perturb, -1, width, height ) )
		return 1;
	const int otherW = width == 320 ? 480 : 320, otherH = width == 320 ? 270 : 180;
	int failures = 0;
	auto step = [ & ]( int frame, int w, int h, const char* what ) {
		const std::vector< palette::Colour > before = session.plugin.KMeansForTest().Centres();
		const int coldBefore                        = session.plugin.KMeansForTest().ColdStarts();
		if( w != session.width || h != session.height )
			session.resize( w, h );
		if( !session.render( frame, buildCard( w, h, frame ) ) )
		{
			++failures;
			return;
		}
		const auto& seed = session.plugin.KMeansForTest().LastSeed();
		bool same        = seed.size() == before.size();
		for( size_t k = 0; same && k < seed.size(); ++k )
			same = std::memcmp( &seed[ k ], &before[ k ], sizeof( palette::Colour ) ) == 0;
		//The grid is 160 x Auto: the same 90 picks at every 16:9 raster, so
		//the loom must also have remembered its last frame.
		const bool remembered = session.plugin.ClothForTest().remembered;
		const bool ok         = same && remembered && session.plugin.KMeansForTest().ColdStarts() == coldBefore;
		if( !quiet )
			std::printf( "resize %s to %dx%d at frame %d: started from the shuttles it had: %s; cold starts %d; the loom remembered its "
			             "last frame (%d x %d): %s  %s\n",
			             what, w, h, frame, same ? "yes" : "NO", session.plugin.KMeansForTest().ColdStarts(), session.plugin.ClothForTest().ends,
			             session.plugin.ClothForTest().picks, remembered ? "yes" : "NO", verdict( ok ) );
		if( !ok )
			++failures;
	};
	for( int frame = 0; frame < 6; ++frame )
		if( !session.render( frame, buildCard( width, height, frame ) ) )
			return 1;
	step( 6, otherW, otherH, "out" );
	step( 7, otherW, otherH, "held" );
	step( 8, width, height, "back" );
	session.end();
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "resize: the shuttles and the loom's memory survive a change of raster" : "resize: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --alpha
//
// The output alpha is a decision, not an accident: Resolume's demo clips are
// DXV with alpha (88% of a Galactucity frame is fully transparent), and an
// effect that passed the clip's alpha through would weave a cloth with holes
// in it. A cloth has none. On the card with its left half at alpha 0:
//
//   Mix 1    every output alpha is 255;
//   Mix 0    the output IS the source, byte for byte, alpha included;
//   Mix 0.5  every alpha is mix( a, 255, 0.5 ), to one 8-bit step (the
//            blend is in float, the store rounds).
//
// Negative control: a cloth that takes the clip's alpha.
//---------------------------------------------------------------------------
int runAlpha( int width, int height, int perturb = 0, bool quiet = false )
{
	Image source = buildCard( width, height, 0 );
	for( int y = 0; y < height; ++y )
		for( int x = 0; x < width / 2; ++x )
			source[ ( static_cast< size_t >( y ) * width + x ) * 4 + 3 ] = 0;
	int failures = 0;
	for( float mix : { 1.0f, 0.0f, 0.5f } )
	{
		Still still;
		if( !renderStill( width, height, { { "Mix", mix }, { "Thread Shading", 1.0f } }, source, perturb, still ) )
			return failures + 1;
		int wrong = 0;
		for( size_t i = 0; i < source.size(); i += 4 )
		{
			const int a = still.picture[ i + 3 ], s = source[ i + 3 ];
			if( mix == 1.0f && a != 255 )
				++wrong;
			else if( mix == 0.0f && std::memcmp( &still.picture[ i ], &source[ i ], 4 ) != 0 )
				++wrong;
			else if( mix == 0.5f && std::abs( a - static_cast< int >( std::lround( 0.5 * s + 127.5 ) ) ) > 1 )
				++wrong;
		}
		const bool ok = wrong == 0;
		if( !quiet )
			std::printf( "alpha, Mix %.1f, on a card half transparent: %d of %zu pixels wrong  %s\n", mix, wrong, source.size() / 4, verdict( ok ) );
		if( !ok )
			++failures;
	}
	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "alpha: the cloth is opaque, and Mix blends the whole RGBA" : "alpha: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --ties
//
// Over a black ground crossed by bright picks, the ties scatter: read from
// the PICTURE, with Thread Shading 0 (a crossing is exactly its top thread).
// A crossing is over the black ground when every source pixel whose centre
// falls in it is black; it is a SPECK when it shows neither the warp (within
// one 8-bit step) nor anything darker than the warp -- a bright weft tied
// through a black warp float. Over the black crossings, p is the share that
// are specks. For lags d = 1, 2, 3 picks, the share of specks whose end also
// shows a speck d picks above (both over black) is the vertical alignment at
// that lag; lag 2 is a bright pick through one dark pick, the dashes filming
// found. The claim: at no lag is it above p, which is what ties scattered
// with no vertical order at all would give. The tolerance is chance itself,
// not a fitted number. A satin puts no two ties in one end within Max Float
// picks, so the fix sits far below it, and v0.1.0 far above (below).
//
// Two grounds (two figures and a bar; one disc) x Max Float 6 and 10 (the
// default), otherwise the baseline. At least 100 specks, or there was nothing
// to measure.
//
// Negative control: v0.1.0's tie cost (the lattice's discount alone), where
// the carry places the ties and they line up.
//---------------------------------------------------------------------------
int runTies( int width, int height, int perturb = 0, bool quiet = false )
{
	int failures = 0;
	double worstLift = 0.0;
	for( int disc = 0; disc < 2; ++disc )
	{
		const Image ground = buildGround( width, height, disc != 0 );
		for( int M : { 6, 10 } )
		{
			Still still;
			if( !renderStill( width, height, { { "Max Float", static_cast< float >( M ) } }, ground, perturb, still ) )
				return failures + 1;
			const int E = still.cloth.ends, P = still.cloth.picks;
			//Which crossings are over the black ground: every pixel in them black.
			std::vector< uint8_t > black( static_cast< size_t >( E ) * P, 1 );
			for( int y = 0; y < height; ++y )
				for( int x = 0; x < width; ++x )
				{
					const unsigned char* q = pixelAt( ground, width, x, y );
					if( q[ 0 ] != 0 || q[ 1 ] != 0 || q[ 2 ] != 0 )
					{
						const int i = std::min( E - 1, static_cast< int >( ( x + 0.5 ) * E / width ) );
						const int j = std::min( P - 1, static_cast< int >( ( y + 0.5 ) * P / height ) );
						black[ static_cast< size_t >( j ) * E + i ] = 0;
					}
				}
			int warp[ 3 ];
			expectedBytes( still.warp, warp );
			const double warpLuma = 0.2126 * warp[ 0 ] + 0.7152 * warp[ 1 ] + 0.0722 * warp[ 2 ];
			std::vector< uint8_t > speck( black.size(), 0 );
			long blacks = 0, specks = 0;
			for( int j = 0; j < P; ++j )
				for( int i = 0; i < E; ++i )
				{
					const size_t k = static_cast< size_t >( j ) * E + i;
					if( !black[ k ] )
						continue;
					++blacks;
					const unsigned char* q = pixelAt( still.picture, width, centrePixel( i, E, width ), centrePixel( j, P, height ) );
					const double luma      = 0.2126 * q[ 0 ] + 0.7152 * q[ 1 ] + 0.0722 * q[ 2 ];
					speck[ k ]             = !within1( q, warp ) && luma > warpLuma ? 1 : 0;
					specks += speck[ k ];
				}
			const double p = blacks > 0 ? static_cast< double >( specks ) / static_cast< double >( blacks ) : 0.0;
			double lift[ 3 ] = { 0, 0, 0 };
			bool ok          = specks >= 100;
			for( int d = 1; d <= 3; ++d )
			{
				long below = 0, aligned = 0;
				for( int j = d; j < P; ++j )
					for( int i = 0; i < E; ++i )
					{
						const size_t k = static_cast< size_t >( j ) * E + i, above = static_cast< size_t >( j - d ) * E + i;
						if( speck[ k ] && black[ above ] )
						{
							++below;
							aligned += speck[ above ];
						}
					}
				const double share = below > 0 ? static_cast< double >( aligned ) / static_cast< double >( below ) : 0.0;
				lift[ d - 1 ]      = p > 0.0 ? share / p : 0.0;
				ok                 = ok && share <= p;
				worstLift          = std::max( worstLift, lift[ d - 1 ] );
			}
			if( !ok )
				++failures;
			if( !quiet )
				std::printf( "ties %-7s Max Float %2d: %ld black crossings, %ld specks (p %.4f); a speck above a speck, over chance, at 1 / 2 / 3 picks: "
				             "%.2f / %.2f / %.2f  %s\n",
				             disc ? "disc" : "figures", M, blacks, specks, p, lift[ 0 ], lift[ 1 ], lift[ 2 ], verdict( ok ) );
		}
	}
	if( !quiet )
		std::printf( "%s (worst %.2f of chance)\n",
		             failures == 0 ? "ties: over a black ground the ties are no more lined up down the ends than chance" : "ties: FAILURES -- the ties line up",
		             worstLift );
	return failures;
}

//---------------------------------------------------------------------------
// --readback
//
// Resolume draws each instant two or more times -- its preview, its output,
// its thumbnails -- with SetTime repeating the same time. A weave is the
// cells pass, a read-back that stalls the whole pipeline, the k-means and the
// loom for every pick, and both of the cloth's memories (the k-means' warm
// start, the loom's last cloth) step with it. So a draw whose host time has
// not moved must weave nothing and draw what the one draw of that instant
// drew. With the threads shaded and Max Float 10:
//
//   Resolume     16 frames of busy footage (a new random picture each frame,
//                which the k-means cannot settle in one draw's iterations),
//                each drawn 3 times, the time in milliseconds and again in
//                seconds: 16 weaves, and all 48 draws byte-identical to the
//                same frame drawn once (frames 14 and 15 must differ, or the
//                comparison could see nothing)
//   Zoom moved between two draws of an instant: no weave, and the picture
//                is that frame drawn once at that Zoom
//   Max Float moved between them: a weave
//   another raster at the instant, the same grid (a thumbnail): no weave;
//                another grid (4:3, Picks Auto): a weave
//   a stopped clock, 20 draws at one time over a moving picture: the first,
//                then 8 repeats, then every draw: 12 weaves
//   a clock that goes back (0, 1, 2, 1, 0): 5 weaves
//   a host that never sends a time, 4 frames drawn 3 times: 12 weaves
//
// The rest on the moving card. Negative control: every draw weaves, as
// v0.1.1 did (where a busy frame drawn 3 times was a different cloth from
// the frame drawn once on most of its pixels).
//---------------------------------------------------------------------------
int runReadback( int width, int height, int perturb = 0, bool quiet = false )
{
	const Settings settings = { { "Thread Shading", 1.0f }, { "Max Float", 10.0f } };
	int failures            = 0;
	auto report             = [ & ]( bool ok, const char* format, auto... args ) {
		if( !ok )
			++failures;
		if( quiet )
			return;
		std::printf( format, args... );
		std::printf( "  %s\n", verdict( ok ) );
	};

	//Resolume, in its unit and in the harness's.
	constexpr int kFrames = 16;
	auto footage          = [ & ]( int frame ) { return buildNoise( width, height, 1000u + static_cast< uint32_t >( frame ) ); };
	for( const double unit : { 1000.0, 1.0 } )
	{
		std::vector< Image > once;
		{
			Session session;
			session.repeat   = 1;
			session.hostUnit = unit;
			if( !prepare( session, settings, perturb, -1, width, height ) )
				return failures + 1;
			for( int frame = 0; frame < kFrames; ++frame )
			{
				if( !session.render( frame, footage( frame ) ) )
					return failures + 1;
				once.push_back( session.readBack() );
			}
			session.end();
		}
		int differing = 0, draws = 0, weaves = 0;
		size_t worstPixels = 0;
		{
			Session session;
			session.repeat   = 3;
			session.hostUnit = unit;
			if( !prepare( session, settings, perturb, -1, width, height ) )
				return failures + 1;
			int frame = 0;
			session.afterProcess = [ & ] {
				const Image drawn = session.readBack();
				const Image& want = once[ static_cast< size_t >( frame ) ];
				size_t pixels     = 0;
				for( size_t i = 0; i < drawn.size(); i += 4 )
					pixels += std::memcmp( &drawn[ i ], &want[ i ], 4 ) != 0;
				differing += pixels > 0;
				worstPixels = std::max( worstPixels, pixels );
				++draws;
			};
			for( frame = 0; frame < kFrames; ++frame )
				if( !session.render( frame, footage( frame ) ) )
					return failures + 1;
			session.afterProcess = nullptr;
			weaves               = session.plugin.WeavesForTest();
			session.end();
		}
		const bool control = once[ kFrames - 2 ] != once[ kFrames - 1 ];
		report( weaves == kFrames && differing == 0 && control,
		        "readback, %d frames of busy footage drawn 3 times each, host time in %s: %d weaves in %d draws (want %d); %d draws "
		        "differ from the frame drawn once (at most %.1f%% of pixels); frames %d and %d differ: %s",
		        kFrames, unit == 1000.0 ? "milliseconds" : "seconds", weaves, draws, kFrames, differing,
		        100.0 * static_cast< double >( worstPixels ) / ( static_cast< double >( width ) * height ), kFrames - 2, kFrames - 1,
		        control ? "yes" : "NO" );
	}

	//Controls moved between two draws of one instant, and other rasters.
	{
		Image zoomedOnce;
		{
			Session session;
			session.repeat = 1;
			if( !prepare( session, settings, perturb, -1, width, height ) )
				return failures + 1;
			for( int frame = 0; frame <= 6; ++frame )
			{
				if( frame == 6 )
					set( session.plugin, "Zoom", 0.5f );
				if( !session.render( frame, buildCard( width, height, frame ) ) )
					return failures + 1;
			}
			zoomedOnce = session.readBack();
			session.end();
		}
		Session session;
		session.repeat = 1;
		if( !prepare( session, settings, perturb, -1, width, height ) )
			return failures + 1;
		for( int frame = 0; frame < 6; ++frame )
			if( !session.render( frame, buildCard( width, height, frame ) ) )
				return failures + 1;
		auto drawAgain = [ & ]( int frame ) {
			const int before = session.plugin.WeavesForTest();
			session.render( frame, buildCard( session.width, session.height, frame ) );
			return session.plugin.WeavesForTest() - before;
		};
		drawAgain( 6 );
		set( session.plugin, "Zoom", 0.5f );
		const int zoomWeaves  = drawAgain( 6 );
		const bool zoomSame   = session.readBack() == zoomedOnce;
		set( session.plugin, "Zoom", 0.0f );
		drawAgain( 7 );
		set( session.plugin, "Max Float", 8.0f );
		const int floatWeaves = drawAgain( 7 );
		report( zoomWeaves == 0 && zoomSame,
		        "readback, Zoom moved between two draws of an instant: %d weaves (want 0); the picture is the frame drawn once at that "
		        "Zoom: %s",
		        zoomWeaves, zoomSame ? "yes" : "NO" );
		report( floatWeaves == 1, "readback, Max Float moved between two draws of an instant: %d weaves (want 1)", floatWeaves );

		const int otherW = width == 320 ? 480 : 320, otherH = width == 320 ? 270 : 180;
		drawAgain( 8 );
		session.resize( otherW, otherH );
		const int sameGrid  = drawAgain( 8 );
		session.resize( otherH * 4 / 3, otherH );
		const int otherGrid = drawAgain( 8 );
		report( sameGrid == 0 && otherGrid == 1,
		        "readback, the instant again at %dx%d (the same grid): %d weaves (want 0); at %dx%d (another grid): %d (want 1)", otherW,
		        otherH, sameGrid, otherH * 4 / 3, otherH, otherGrid );
		session.end();
	}

	//Clocks that are not Resolume's.
	auto weavesOver = [ & ]( const std::vector< int >& times, bool sendTime, int repeat ) {
		Session session;
		session.repeat   = repeat;
		session.sendTime = sendTime;
		if( !prepare( session, settings, perturb, -1, width, height ) )
			return -1;
		for( size_t k = 0; k < times.size(); ++k )
			if( !session.render( times[ k ], buildCard( width, height, static_cast< int >( k ) ) ) )
				return -1;
		const int weaves = session.plugin.WeavesForTest();
		session.end();
		return weaves;
	};
	const int stopped = weavesOver( std::vector< int >( 20, 0 ), true, 1 );
	report( stopped == 12, "readback, a stopped clock, 20 draws at one host time over a moving picture: %d weaves (want 12: the first, "
	                       "then %d repeats, then every draw)",
	        stopped, Jacquard::kMaxRepeats );
	const int back = weavesOver( { 0, 1, 2, 1, 0 }, true, 1 );
	report( back == 5, "readback, a clock that goes back (0, 1, 2, 1, 0): %d weaves (want 5)", back );
	const int untimed = weavesOver( { 0, 1, 2, 3 }, false, 3 );
	report( untimed == 12, "readback, a host that never sends a time, 4 frames drawn 3 times: %d weaves (want 12)", untimed );

	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "readback: a repeat draw of an instant weaves nothing and draws what one draw would"
		                                   : "readback: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --glstate
//
// A host keeps its own GL state across a plugin call and draws the rest of
// the composition with what it finds. So before every ProcessOpenGL, every
// piece of state the passes touch is set to something that is NOT its
// default -- blending on and additive, a depth test, a scissor round a
// quarter of the frame, culling everything, texture unit 3 active with a
// texture on each of units 0 to 3, a program, a vertex array, an array
// buffer, pixel pack and unpack buffers, pack and unpack alignments, pack and
// unpack row lengths, a clear colour, a read framebuffer that is not the
// draw one -- and read back after it. Every item must come back as it was
// set, on every draw, and the picture must be identical, byte for byte, to
// the same frames drawn from a clean state: what the host left on must not
// reach the passes. The moving card with the threads shaded, and Ends 157
// on the first frame (an odd width, so the lift's rows are not a multiple of
// four bytes) before 160, so the buffers are allocated twice under it.
// Then InitGL and DeInitGL, each with all of it dirty.
//---------------------------------------------------------------------------
struct GlProbe
{
	GLuint textures[ 4 ] = {};
	GLuint program = 0, vao = 0, arrayBuffer = 0, packBuffer = 0, unpackBuffer = 0;
	GLuint readTexture = 0, readFBO = 0;
	int width = 0, height = 0;
	GLuint drawFBO = 0;

	void make()
	{
		const unsigned char texel[ 4 ] = { 10, 20, 30, 40 };
		for( GLuint& t : textures )
			t = makeTexture( 1, 1, GL_RGBA8, GL_UNSIGNED_BYTE, texel );

		const char* vertex   = "#version 410 core\nlayout( location = 0 ) in vec4 p;\nvoid main() { gl_Position = p; }\n";
		const char* fragment = "#version 410 core\nout vec4 c;\nvoid main() { c = vec4( 1.0 ); }\n";
		const GLuint vs      = glCreateShader( GL_VERTEX_SHADER );
		const GLuint fs      = glCreateShader( GL_FRAGMENT_SHADER );
		glShaderSource( vs, 1, &vertex, nullptr );
		glShaderSource( fs, 1, &fragment, nullptr );
		glCompileShader( vs );
		glCompileShader( fs );
		program = glCreateProgram();
		glAttachShader( program, vs );
		glAttachShader( program, fs );
		glLinkProgram( program );
		glDeleteShader( vs );
		glDeleteShader( fs );

		glGenVertexArrays( 1, &vao );
		GLuint buffers[ 3 ] = {};
		glGenBuffers( 3, buffers );
		arrayBuffer  = buffers[ 0 ];
		packBuffer   = buffers[ 1 ];
		unpackBuffer = buffers[ 2 ];
		for( GLuint b : buffers )
		{
			glBindBuffer( GL_COPY_WRITE_BUFFER, b );
			glBufferData( GL_COPY_WRITE_BUFFER, 64, nullptr, GL_STATIC_DRAW );
		}
		glBindBuffer( GL_COPY_WRITE_BUFFER, 0 );

		readTexture = makeTexture( 1, 1, GL_RGBA8, GL_UNSIGNED_BYTE, texel );
		readFBO     = makeFramebuffer( readTexture );
		glBindFramebuffer( GL_FRAMEBUFFER, 0 );
	}

	void drop()
	{
		glDeleteTextures( 4, textures );
		glDeleteProgram( program );
		glDeleteVertexArrays( 1, &vao );
		const GLuint buffers[ 3 ] = { arrayBuffer, packBuffer, unpackBuffer };
		glDeleteBuffers( 3, buffers );
		glDeleteFramebuffers( 1, &readFBO );
		glDeleteTextures( 1, &readTexture );
	}

	/// Which state to leave dirty: what a host keeps bound between calls
	/// (`kept`), what would change what a pass draws (`reaching`), and pixel
	/// buffers with row lengths (`buffers`), which would change what the
	/// read-back writes and an upload reads.
	bool kept = true, reaching = true, buffers = true;

	/// What a host might have left: none of it the default.
	void dirty() const
	{
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, drawFBO );
		glViewport( 0, 0, width, height );//the host's viewport is its output
		if( kept )
		{
			glBindFramebuffer( GL_READ_FRAMEBUFFER, readFBO );
			glClearColor( 0.25f, 0.5f, 0.75f, 1.0f );
			for( int u = 0; u < 4; ++u )
			{
				glActiveTexture( static_cast< GLenum >( GL_TEXTURE0 + u ) );
				glBindTexture( GL_TEXTURE_2D, textures[ u ] );
			}
			glActiveTexture( GL_TEXTURE3 );
			glUseProgram( program );
			glBindVertexArray( vao );
			glBindBuffer( GL_ARRAY_BUFFER, arrayBuffer );
			glPixelStorei( GL_PACK_ALIGNMENT, 2 );
			glPixelStorei( GL_UNPACK_ALIGNMENT, 8 );
		}
		if( reaching )
		{
			glEnable( GL_BLEND );
			glBlendFunc( GL_ONE, GL_ONE );
			glEnable( GL_DEPTH_TEST );
			glEnable( GL_SCISSOR_TEST );
			glScissor( 0, 0, width / 2, height / 2 );
			glEnable( GL_CULL_FACE );
			glCullFace( GL_FRONT_AND_BACK );
		}
		if( buffers )
		{
			glBindBuffer( GL_PIXEL_PACK_BUFFER, packBuffer );
			glBindBuffer( GL_PIXEL_UNPACK_BUFFER, unpackBuffer );
			glPixelStorei( GL_PACK_ROW_LENGTH, 3 );
			glPixelStorei( GL_UNPACK_ROW_LENGTH, 3 );
		}
	}

	/// Each item that did not come back as `dirty` left it (or as `clean`
	/// left it, for what this pass did not dirty).
	std::vector< std::string > changed() const
	{
		std::vector< std::string > out;
		auto integer = [ & ]( const char* name, GLenum what, GLint want ) {
			GLint v = 0;
			glGetIntegerv( what, &v );
			if( v != want )
				out.push_back( std::string( name ) + " " + std::to_string( want ) + " -> " + std::to_string( v ) );
		};
		auto enabled = [ & ]( const char* name, GLenum cap, bool want ) {
			if( ( glIsEnabled( cap ) == GL_TRUE ) != want )
				out.push_back( std::string( name ) + ( want ? " on -> off" : " off -> on" ) );
		};
		auto id = []( GLuint object, bool dirtied ) { return dirtied ? static_cast< GLint >( object ) : 0; };

		GLint viewport[ 4 ] = {};
		glGetIntegerv( GL_VIEWPORT, viewport );
		if( viewport[ 0 ] != 0 || viewport[ 1 ] != 0 || viewport[ 2 ] != width || viewport[ 3 ] != height )
			out.push_back( "viewport" );
		GLfloat clear[ 4 ] = {};
		glGetFloatv( GL_COLOR_CLEAR_VALUE, clear );
		const GLfloat wantClear[ 4 ] = { kept ? 0.25f : 0.0f, kept ? 0.5f : 0.0f, kept ? 0.75f : 0.0f, kept ? 1.0f : 0.0f };
		if( std::memcmp( clear, wantClear, sizeof( clear ) ) != 0 )
			out.push_back( "clear colour" );
		integer( "active texture", GL_ACTIVE_TEXTURE, kept ? GL_TEXTURE3 : GL_TEXTURE0 );
		for( int u = 0; u < 4; ++u )
		{
			glActiveTexture( static_cast< GLenum >( GL_TEXTURE0 + u ) );
			const std::string name = "texture on unit " + std::to_string( u );
			integer( name.c_str(), GL_TEXTURE_BINDING_2D, id( textures[ u ], kept ) );
		}
		glActiveTexture( kept ? GL_TEXTURE3 : GL_TEXTURE0 );
		integer( "program", GL_CURRENT_PROGRAM, id( program, kept ) );
		integer( "vertex array", GL_VERTEX_ARRAY_BINDING, id( vao, kept ) );
		integer( "array buffer", GL_ARRAY_BUFFER_BINDING, id( arrayBuffer, kept ) );
		integer( "pack alignment", GL_PACK_ALIGNMENT, kept ? 2 : 4 );
		integer( "unpack alignment", GL_UNPACK_ALIGNMENT, kept ? 8 : 4 );
		integer( "draw framebuffer", GL_DRAW_FRAMEBUFFER_BINDING, static_cast< GLint >( drawFBO ) );
		integer( "read framebuffer", GL_READ_FRAMEBUFFER_BINDING, static_cast< GLint >( kept ? readFBO : drawFBO ) );

		enabled( "blend", GL_BLEND, reaching );
		integer( "blend src", GL_BLEND_SRC_RGB, GL_ONE );
		integer( "blend dst", GL_BLEND_DST_RGB, reaching ? GL_ONE : GL_ZERO );
		enabled( "depth test", GL_DEPTH_TEST, reaching );
		enabled( "scissor test", GL_SCISSOR_TEST, reaching );
		if( reaching )
		{
			GLint scissor[ 4 ] = {};
			glGetIntegerv( GL_SCISSOR_BOX, scissor );
			if( scissor[ 0 ] != 0 || scissor[ 1 ] != 0 || scissor[ 2 ] != width / 2 || scissor[ 3 ] != height / 2 )
				out.push_back( "scissor box" );
		}
		enabled( "cull face", GL_CULL_FACE, reaching );
		integer( "cull mode", GL_CULL_FACE_MODE, reaching ? GL_FRONT_AND_BACK : GL_BACK );
		integer( "pack buffer", GL_PIXEL_PACK_BUFFER_BINDING, id( packBuffer, buffers ) );
		integer( "unpack buffer", GL_PIXEL_UNPACK_BUFFER_BINDING, id( unpackBuffer, buffers ) );
		integer( "pack row length", GL_PACK_ROW_LENGTH, buffers ? 3 : 0 );
		integer( "unpack row length", GL_UNPACK_ROW_LENGTH, buffers ? 3 : 0 );
		return out;
	}

	/// Back to GL's defaults, so the harness's own uploads and reads work.
	static void clean()
	{
		for( int u = 3; u >= 0; --u )
		{
			glActiveTexture( static_cast< GLenum >( GL_TEXTURE0 + u ) );
			glBindTexture( GL_TEXTURE_2D, 0 );
		}
		glUseProgram( 0 );
		glBindVertexArray( 0 );
		glBindBuffer( GL_ARRAY_BUFFER, 0 );
		glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		glBindBuffer( GL_PIXEL_UNPACK_BUFFER, 0 );
		glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
		glPixelStorei( GL_PACK_ROW_LENGTH, 0 );
		glPixelStorei( GL_UNPACK_ROW_LENGTH, 0 );
		glDisable( GL_BLEND );
		glBlendFunc( GL_ONE, GL_ZERO );
		glDisable( GL_DEPTH_TEST );
		glDisable( GL_SCISSOR_TEST );
		glDisable( GL_CULL_FACE );
		glCullFace( GL_BACK );
		glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
		glBindFramebuffer( GL_FRAMEBUFFER, 0 );
	}
};

int runGlState( int width, int height, bool quiet = false )
{
	const Settings settings = { { "Thread Shading", 1.0f }, { "Ends", 157.0f } };
	constexpr int kFrames   = 4;
	//Frame 0 at 157 ends, the rest at 160: two allocations of every buffer.
	auto drawAll = [ & ]( Session& session ) {
		int failed = 0;
		for( int frame = 0; frame < kFrames; ++frame )
		{
			if( frame == 1 )
				set( session.plugin, "Ends", 160.0f );
			if( !session.render( frame, buildCard( width, height, frame ) ) )
				++failed;
		}
		return failed;
	};

	Image clean;
	{
		Session session;
		if( !prepare( session, settings, 0, -1, width, height ) )
			return 1;
		drawAll( session );
		clean = session.readBack();
		session.end();
	}

	struct Pass
	{
		const char* name;
		bool kept, reaching, buffers;
	};
	const Pass passes[] = {
		{ "what a host keeps bound (textures, units, program, arrays, alignments, clear colour, read framebuffer)", true, false, false },
		{ "what would change the passes (blend, depth, scissor, cull)", false, true, false },
		{ "what would change the read-back and the upload (pack and unpack buffers, row lengths)", false, false, true },
		{ "all of it at once", true, true, true },
	};

	int failures = 0;
	for( const Pass& pass : passes )
	{
		std::vector< std::string > firstChanged;
		int drawsChanged = 0, framesFailed = 0;
		Image dirty;
		{
			Session session;
			if( !prepare( session, settings, 0, -1, width, height ) )
				return 1;
			GlProbe probe;
			probe.make();
			probe.width    = width;
			probe.height   = height;
			probe.drawFBO  = session.outputFBO;
			probe.kept     = pass.kept;
			probe.reaching = pass.reaching;
			probe.buffers  = pass.buffers;
			GlProbe::clean();//as the previous draw's afterProcess would have
			session.beforeProcess = [ & ] { probe.dirty(); };
			session.afterProcess  = [ & ] {
				const std::vector< std::string > changed = probe.changed();
				if( !changed.empty() )
				{
					++drawsChanged;
					if( firstChanged.empty() )
						firstChanged = changed;
				}
				GlProbe::clean();
			};
			framesFailed          = drawAll( session );
			session.beforeProcess = nullptr;
			session.afterProcess  = nullptr;
			dirty                 = session.readBack();
			probe.drop();
			session.end();
		}

		size_t differing = 0;
		for( size_t i = 0; i < clean.size(); ++i )
			if( clean[ i ] != dirty[ i ] )
				++differing;

		const int draws      = kFrames * std::max( 1, gRepeat );
		const bool stateOk   = drawsChanged == 0;
		const bool pictureOk = differing == 0 && framesFailed == 0;
		failures += !stateOk + !pictureOk;
		if( !quiet )
		{
			std::printf( "glstate, %s:\n", pass.name );
			std::printf( "  %d of %d draws gave the host back changed state  %s\n", drawsChanged, draws, verdict( stateOk ) );
			for( const std::string& item : firstChanged )
				std::printf( "      %s\n", item.c_str() );
			std::printf( "  against a clean state, %zu of %zu bytes differ, %d frames failed  %s\n", differing, clean.size(), framesFailed,
			             verdict( pictureOk ) );
		}
	}

	//InitGL and DeInitGL, with everything dirty: compiling the shaders and
	//making the quad (whose scopes bind a vertex array and an array buffer)
	//must leave the host's state as it was, and so must releasing them.
	{
		Jacquard plugin;
		GlProbe probe;
		probe.make();
		probe.width  = width;
		probe.height = height;
		GlProbe::clean();
		probe.drawFBO = 0;
		probe.dirty();
		FFGLViewportStruct viewport = {};
		viewport.width              = static_cast< FFUInt32 >( width );
		viewport.height             = static_cast< FFUInt32 >( height );
		const bool initialised      = plugin.InitGL( &viewport ) == FF_SUCCESS;
		const std::vector< std::string > afterInit = probe.changed();
		GlProbe::clean();
		probe.dirty();
		if( initialised )
			plugin.DeInitGL();
		const std::vector< std::string > afterDeInit = probe.changed();
		GlProbe::clean();
		probe.drop();
		const bool initOk   = initialised && afterInit.empty();
		const bool deInitOk = afterDeInit.empty();
		failures += !initOk + !deInitOk;
		if( !quiet )
		{
			std::printf( "glstate, InitGL with all of it at once: %zu items changed%s  %s\n", afterInit.size(),
			             initialised ? "" : ", and it failed", verdict( initOk ) );
			for( const std::string& item : afterInit )
				std::printf( "      %s\n", item.c_str() );
			std::printf( "glstate, DeInitGL with all of it at once: %zu items changed  %s\n", afterDeInit.size(), verdict( deInitOk ) );
			for( const std::string& item : afterDeInit )
				std::printf( "      %s\n", item.c_str() );
		}
	}

	if( !quiet )
		std::printf( "%s\n", failures == 0 ? "glstate: the host's state comes back as it was, and none of it reaches the passes"
		                                   : "glstate: FAILURES" );
	return failures;
}

//---------------------------------------------------------------------------
// --construct
//
// A constructor must take microseconds. Arena 7.29 deinitialises one
// instance on another thread while it constructs the next, and the SDK's
// prototype can be deleted mid-instantiateGL behind a slow constructor. The
// first construction in a process used to open the log: fork a shell for
// `mkdir -p '<folder>'` -- milliseconds, and broken outright by a quote in the
// path -- and write a line.
//
// Run first in its own process (main does so), with JACQUARD_LOG_DIR naming
// a folder that does not exist yet (main makes one with a quote in its name
// unless it is set): 50 constructions, the first under a millisecond, no
// folder made by any of them, and after InitGL a log in that folder that
// says the plugin loaded.
//---------------------------------------------------------------------------
int runConstruct( int width, int height )
{
	const char* const dir    = std::getenv( "JACQUARD_LOG_DIR" );
	const std::string folder = dir != nullptr ? dir : "";
	struct stat info {};
	if( folder.empty() || ::stat( folder.c_str(), &info ) == 0 )
	{
		std::printf( "construct: needs JACQUARD_LOG_DIR naming a folder that does not exist yet (main does this)\n" );
		return 1;
	}

	const int count = 50;
	double first = 0.0, slowest = 0.0;
	std::vector< Jacquard* > made;
	for( int i = 0; i < count; ++i )
	{
		const auto start = std::chrono::steady_clock::now();
		made.push_back( new Jacquard() );
		const double us = std::chrono::duration< double, std::micro >( std::chrono::steady_clock::now() - start ).count();
		if( i == 0 )
			first = us;
		slowest = std::max( slowest, us );
	}
	const bool noFolder = ::stat( folder.c_str(), &info ) != 0;

	FFGLViewportStruct viewport = {};
	viewport.width              = static_cast< FFUInt32 >( width );
	viewport.height             = static_cast< FFUInt32 >( height );
	const bool initialised      = made[ 0 ]->InitGL( &viewport ) == FF_SUCCESS;
	if( initialised )
		made[ 0 ]->DeInitGL();
	for( Jacquard* j : made )
		delete j;

	std::ifstream log( diag::logPath() );
	std::string line;
	bool loaded = false;
	while( std::getline( log, line ) )
		loaded = loaded || line.find( "plugin loaded" ) != std::string::npos;

	const bool fast = first < 1000.0;
	const bool ok   = fast && noFolder && initialised && loaded;
	std::printf( "construct: %d instances, the first %.0f us (under 1000), the slowest %.0f us  %s\n", count, first, slowest,
	             verdict( fast ) );
	std::printf( "construct: no log folder made by a constructor  %s\n", verdict( noFolder ) );
	std::printf( "construct: after InitGL the log is in %s and says the plugin loaded: %s  %s\n", folder.c_str(), loaded ? "yes" : "no",
	             verdict( loaded && initialised ) );
	std::printf( "%s\n", ok ? "construct: a constructor takes microseconds and touches no file" : "construct: FAILURES" );
	return ok ? 0 : 1;
}

//---------------------------------------------------------------------------
// --negative
//
// A check that cannot fail is not a check. Each of these perturbs the MODEL
// through a hook the shipped plugin carries at zero, and asserts that the
// check catches it.
//---------------------------------------------------------------------------
int runNegative( int width, int height )
{
	struct Control
	{
		const char* name;
		int failuresSeen;
	};
	const Control controls[] = {
		{ "optimal with the greedy weaver                  ", runOptimal( weave::kPerturbGreedy, true ) },
		{ "floats with the float limit dropped             ", runFloats( width, height, weave::kPerturbNoFloatLimit, true ) },
		{ "coverage with every twill one crossing heavier  ", runCoverage( width, height, weave::kPerturbCoverage, true ) },
		{ "twill with twills that do not step              ", runTwill( width, height, weave::kPerturbTwillStep0, true ) },
		{ "shuttle with odd ends in the next shuttle       ", runShuttle( width, height, weave::kPerturbTwoWefts, true ) },
		{ "distance with each pick's weft swapped          ", runDistance( width, height, weave::kPerturbScramble, true ) },
		{ "resize with a loom that forgets on a resize     ", runResize( width, height, weave::kPerturbColdResize, true ) },
		{ "alpha with a cloth that takes the clip's alpha  ", runAlpha( width, height, weave::kPerturbAlphaThrough, true ) },
		{ "ties with v0.1.0's ties (discount, first step)  ", runTies( width, height, weave::kPerturbTies010, true ) },
		{ "readback with every draw weaving (v0.1.1)       ", runReadback( width, height, weave::kPerturbWeavePerDraw, true ) },
	};
	int failures = 0;
	for( const Control& c : controls )
	{
		const bool ok = c.failuresSeen > 0;
		std::printf( "negative %s: %s  %s\n", c.name, ok ? "it failed" : "it PASSED", verdict( ok ) );
		if( !ok )
			++failures;
	}
	std::printf( "%s\n", failures == 0 ? "negative: every perturbed model is caught" : "negative: FAILURES -- a check cannot fail" );
	return failures;
}

//---------------------------------------------------------------------------
// --names
//---------------------------------------------------------------------------
int runNames()
{
	Jacquard plugin;
	std::set< std::string > seen;
	int failures = 0;
	size_t longest = 0;
	for( const NamedParameter& p : listParameters( plugin ) )
	{
		longest = std::max( longest, p.name.size() );
		if( p.name.size() > 16 )
		{
			std::printf( "names: '%s' is %zu characters  FAILED\n", p.name.c_str(), p.name.size() );
			++failures;
		}
		if( !seen.insert( p.name ).second )
		{
			std::printf( "names: '%s' is declared twice  FAILED\n", p.name.c_str() );
			++failures;
		}
	}
	std::printf( "names: %zu parameters, longest %zu characters, all unique  %s\n", seen.size(), longest, verdict( failures == 0 ) );
	return failures;
}

//---------------------------------------------------------------------------
// --bench
//---------------------------------------------------------------------------
struct BenchResult
{
	double ms  = -1.0;
	double cpu = 0.0;
	int ends = 0, picks = 0;
};

BenchResult benchAt( const std::vector< std::string >& settings, int width, int height, int frames )
{
	BenchResult result;
	Session session;
	for( const std::string& s : settings )
	{
		std::string error;
		applySetting( session.plugin, s, error );
	}
	if( !session.begin( width, height ) )
		return result;

	//The card moves, so every frame is woven afresh -- the real cost. Eight
	//frames of it are uploaded ONCE and cycled by handle, the way a host
	//hands over a texture it already has: the upload is not in the figure.
	constexpr int kCards = 8;
	GLuint textures[ kCards ];
	for( int i = 0; i < kCards; ++i )
	{
		const Image flipped = flipRows( buildCard( width, height, i * 5 ), width, height );
		textures[ i ]       = makeTexture( width, height, GL_RGBA8, GL_UNSIGNED_BYTE, flipped.data() );
	}
	//The CPU half of every draw, a repeat's (none) included.
	double cpu            = 0.0;
	session.afterProcess  = [ & ] { cpu += session.plugin.CpuMillisecondsForTest(); };
	auto renderCard       = [ & ]( int frame ) {
		session.inputStruct.Handle = textures[ frame % kCards ];
		session.renderAt( frame );
	};

	for( int frame = 0; frame < 10; ++frame )
		renderCard( frame );
	glFinish();

	//Best of three: the GPU and the CPU here are shared with other builds,
	//and the minimum is the run nothing else interrupted.
	double best = 1e9, bestCpu = 0.0;
	for( int run = 0; run < 3; ++run )
	{
		cpu              = 0.0;
		const auto start = std::chrono::steady_clock::now();
		for( int frame = 0; frame < frames; ++frame )
			renderCard( 10 + run * frames + frame );
		glFinish();
		const double ms = std::chrono::duration< double, std::milli >( std::chrono::steady_clock::now() - start ).count() / frames;
		if( ms < best )
		{
			best    = ms;
			bestCpu = cpu / frames;
		}
	}
	result.ms    = best;
	result.cpu   = bestCpu;
	result.ends  = session.plugin.ClothForTest().ends;
	result.picks = session.plugin.ClothForTest().picks;

	session.afterProcess       = nullptr;
	session.inputStruct.Handle = session.sourceTexture;
	glDeleteTextures( kCards, textures );
	session.end();
	return result;
}

int runBench( const std::vector< std::string >& settings, int frames )
{
	struct Size
	{
		const char* name;
		int width, height;
	};
	const Size sizes[] = { { "1280x720 ", 1280, 720 }, { "1920x1080", 1920, 1080 }, { "3840x2160", 3840, 2160 } };
	struct Grid
	{
		const char* name;
		std::vector< std::string > extra;
	};
	const Grid grids[] = { { "defaults (160 ends)", {} }, { "largest grid (320 ends)", { "Ends=320" } } };

	std::printf( "%d frames each, each drawn %d time(s) at one host time (--repeat), best of three runs, after a 10-frame warm-up,\n"
	             "glFinish both sides. The figures are per frame, all its draws together.\n\n",
	             frames, std::max( 1, gRepeat ) );
	std::printf( "grid                      resolution   crossings    ms/frame   of which CPU   %% of a 60fps frame\n" );
	for( const Grid& grid : grids )
		for( const Size& size : sizes )
		{
			std::vector< std::string > all = settings;
			all.insert( all.end(), grid.extra.begin(), grid.extra.end() );
			const BenchResult r = benchAt( all, size.width, size.height, frames );
			std::printf( "%-24s  %s    %3d x %3d   %7.3f      %6.3f         %5.1f%%\n", grid.name, size.name, r.ends, r.picks, r.ms, r.cpu,
			             r.ms / 16.667 * 100.0 );
		}
	std::printf( "\nms/frame includes the cells pass, the read-back, the CPU half (the\n"
	             "shuttles' k-means and the loom's programme for every pick) and the render.\n" );
	return 0;
}

//---------------------------------------------------------------------------
// --dump-shaders
//---------------------------------------------------------------------------
int dumpShaders( const std::string& dir )
{
	const std::pair< const char*, std::string > files[] = {
		{ "vertex.vert", shaders::Vertex() },
		{ "cells.frag", shaders::Cells() },
		{ "render.frag", shaders::Render() },
	};
	for( const auto& f : files )
	{
		std::ofstream out( dir + "/" + f.first );
		if( !out )
		{
			std::fprintf( stderr, "cannot write %s/%s\n", dir.c_str(), f.first );
			return 1;
		}
		out << f.second;
	}
	std::printf( "wrote %zu shaders to %s\n", sizeof( files ) / sizeof( files[ 0 ] ), dir.c_str() );
	return 0;
}

//---------------------------------------------------------------------------
// --pipe cue sheet: one 'frame Name Value' per line. Same format as the rest
// of the fleet, so one filming script drives any of them.
//---------------------------------------------------------------------------
using Track = std::vector< std::pair< int, float > >;

std::map< std::string, Track > loadScript( const std::string& path, std::string& error )
{
	std::map< std::string, Track > tracks;
	std::ifstream file( path );
	if( !file )
	{
		error = "cannot open " + path;
		return tracks;
	}

	std::string line;
	int lineNumber = 0;
	while( std::getline( file, line ) )
	{
		++lineNumber;
		const size_t hash = line.find( '#' );
		if( hash != std::string::npos )
			line.erase( hash );
		std::istringstream in( line );

		int frame = 0;
		if( !( in >> frame ) )
			continue;

		std::vector< std::string > words;
		std::string word;
		while( in >> word )
			words.push_back( word );
		if( words.size() < 2 )
		{
			error = path + ":" + std::to_string( lineNumber ) + ": expected `frame Parameter Name value`";
			return {};
		}

		const float value = std::strtof( words.back().c_str(), nullptr );
		words.pop_back();
		std::string name = words.front();
		for( size_t i = 1; i < words.size(); ++i )
			name += " " + words[ i ];

		tracks[ name ].emplace_back( frame, value );
	}

	for( auto& entry : tracks )
		std::stable_sort( entry.second.begin(), entry.second.end(),
		                  []( const std::pair< int, float >& a, const std::pair< int, float >& b ) { return a.first < b.first; } );
	return tracks;
}

/// The value at `frame`: a slider ramps linearly between cues; a stepped
/// parameter holds the last cue at or before the frame.
float valueAt( const Track& track, int frame, bool stepped )
{
	if( track.empty() )
		return 0.0f;
	if( frame <= track.front().first )
		return track.front().second;
	if( frame >= track.back().first )
		return track.back().second;

	for( size_t i = 1; i < track.size(); ++i )
	{
		if( frame < track[ i ].first )
		{
			const auto& a = track[ i - 1 ];
			if( stepped )
				return a.second;
			const auto& b    = track[ i ];
			const float span = static_cast< float >( b.first - a.first );
			const float t    = span > 0.0f ? ( static_cast< float >( frame - a.first ) / span ) : 1.0f;
			return a.second + ( b.second - a.second ) * t;
		}
	}
	return track.back().second;
}

//---------------------------------------------------------------------------
void usage()
{
	std::printf(
		"jqtest -- weave and measure the Jacquard effect\n"
		"\n"
		"  --out PATH          render the test card through the plugin (default /tmp/jacquard.png)\n"
		"  --size WxH          raster (default 1280x720)\n"
		"  --frames N          frames to render before reading back (default 4)\n"
		"  --source S          card (default), noise, grey, halves (red | blue),\n"
		"                      figures, disc (bright shapes on black: --ties' grounds),\n"
		"                      footage (a new random picture every frame: --readback's)\n"
		"  --set \"Name=V\"      set a parameter by its display name. Repeatable.\n"
		"  --list              print every parameter, its kind, default and range, then exit\n"
		"  --names             every name 16 characters or fewer, and unique\n"
		"  --optimal           every pick equals an exhaustive search, exactly (no GL)\n"
		"  --floats            no float runs past Max Float, grid and picture\n"
		"  --coverage          each structure's weft coverage is its stated ratio\n"
		"  --twill             a twill's diagonal runs at atan( pick height / end width )\n"
		"  --shuttle           every pick is one weft colour, a shuttle's\n"
		"  --distance          from a distance the cloth is the picture\n"
		"  --resize            the shuttles and the loom's memory survive a change of raster\n"
		"  --alpha             the cloth is opaque; Mix blends the whole RGBA\n"
		"  --readback          a repeat draw of an instant weaves nothing and draws what one draw would\n"
		"  --glstate           the host's GL state comes back as it was, and none of it reaches the passes\n"
		"  --construct         a constructor takes microseconds and makes no folder (run alone or first)\n"
		"  --ties              over a black ground the ties scatter, not line up down the ends\n"
		"  --negative          every check above can fail\n"
		"  --perturb BITS      run the checks against a perturbed model (Weave.h), verbosely\n"
		"  --bench             time ProcessOpenGL at 720p, 1080p and 4K, default and largest grid\n"
		"  --repeat N          draw every frame N times at the same host time, as Resolume does\n"
		"  --host-ms           send the host time in milliseconds, as Resolume does (default seconds)\n"
		"  --dump-shaders DIR  write the exact GLSL the plugin compiles\n"
		"  --pipe              raw RGBA frames on stdin, raw RGBA frames on stdout\n"
		"  --script PATH       parameter cues for --pipe: 'frame Name Value'; sliders ramp,\n"
		"                      options, booleans, integers and events step\n"
		"  --fail-render-at N  (--pipe) fail the render at frame N, to test the exit path\n"
		"  --help\n"
		"\n"
		"JQTEST_RENDERER=software asks for Apple's software renderer.\n" );
}
} // namespace

int main( int argc, char** argv )
{
	std::string outPath = "/tmp/jacquard.png";
	std::string scriptPath;
	std::string sourceName = "card";
	std::string dumpDir;
	int width        = 1280;
	int height       = 720;
	int frames       = 4;
	int perturb      = 0;
	int failRenderAt = -1;
	bool wantList    = false;
	bool wantBench   = false;
	bool wantPipe    = false;
	std::vector< std::string > settings;
	std::vector< std::string > checks;

	for( int i = 1; i < argc; ++i )
	{
		const std::string argument = argv[ i ];
		const bool hasNext         = i + 1 < argc;

		if( argument == "--help" )
		{
			usage();
			return 0;
		}
		else if( argument == "--out" && hasNext )
			outPath = argv[ ++i ];
		else if( argument == "--script" && hasNext )
			scriptPath = argv[ ++i ];
		else if( argument == "--source" && hasNext )
			sourceName = argv[ ++i ];
		else if( argument == "--perturb" && hasNext )
			perturb = std::atoi( argv[ ++i ] );
		else if( argument == "--fail-render-at" && hasNext )
			failRenderAt = std::atoi( argv[ ++i ] );
		else if( argument == "--dump-shaders" && hasNext )
			dumpDir = argv[ ++i ];
		else if( argument == "--size" && hasNext )
		{
			const std::string size = argv[ ++i ];
			const size_t x         = size.find( 'x' );
			if( x == std::string::npos )
			{
				std::fprintf( stderr, "--size wants WxH\n" );
				return 2;
			}
			width  = std::atoi( size.substr( 0, x ).c_str() );
			height = std::atoi( size.substr( x + 1 ).c_str() );
		}
		else if( argument == "--frames" && hasNext )
			frames = std::atoi( argv[ ++i ] );
		else if( argument == "--repeat" && hasNext )
			gRepeat = std::max( 1, std::atoi( argv[ ++i ] ) );
		else if( argument == "--host-ms" )
			gHostUnit = 1000.0;
		else if( argument == "--set" && hasNext )
			settings.push_back( argv[ ++i ] );
		else if( argument == "--list" )
			wantList = true;
		else if( argument == "--bench" )
			wantBench = true;
		else if( argument == "--pipe" )
			wantPipe = true;
		else if( argument == "--optimal" || argument == "--floats" || argument == "--coverage" || argument == "--twill"
		         || argument == "--shuttle" || argument == "--distance" || argument == "--resize" || argument == "--alpha" || argument == "--ties" || argument == "--negative"
		         || argument == "--names" || argument == "--readback" || argument == "--glstate" || argument == "--construct" )
			checks.push_back( argument );
		else
		{
			std::fprintf( stderr, "unknown argument: %s\n", argument.c_str() );
			usage();
			return 2;
		}
	}

	if( width <= 0 || height <= 0 || frames <= 0 )
	{
		std::fprintf( stderr, "width, height and frames must all be positive\n" );
		return 2;
	}

	if( !dumpDir.empty() )
		return dumpShaders( dumpDir );

	if( wantList )
	{
		//No GL needed, so it is answered before a context is made -- which also
		//means it works on a machine where creating one fails, and in CI.
		Jacquard plugin;
		std::printf( "%3s  %-16s  %-9s  %-8s  %s\n", "id", "name", "kind", "default", "range" );
		for( const NamedParameter& p : listParameters( plugin ) )
			std::printf( "%3u  %-16s  %-9s  %.4f    [%g..%g]\n", p.index, p.name.c_str(), kindName( p ), p.value, p.low, p.high );
		return 0;
	}

	//--optimal and --names need no context either.
	const bool glFree = !checks.empty()
	                    && std::all_of( checks.begin(), checks.end(), []( const std::string& c ) { return c == "--optimal" || c == "--names"; } );
	if( glFree )
	{
		int failures = 0;
		for( const std::string& check : checks )
			failures += check == "--optimal" ? runOptimal( perturb ) : runNames();
		return failures == 0 ? 0 : 1;
	}

	//--construct times the first construction in the process, so it runs
	//before any other check makes an instance, and it wants a log folder of
	//its own: one that does not exist yet, with a quote in its name. Making
	//it was the first constructor's job in the old plugin and is InitGL's
	//now, and a shell-quoted mkdir fails on the quote.
	std::string madeLogParent;
	const auto construct = std::find( checks.begin(), checks.end(), "--construct" );
	if( construct != checks.end() )
	{
		std::rotate( checks.begin(), construct, construct + 1 );
		if( std::getenv( "JACQUARD_LOG_DIR" ) == nullptr )
		{
			const char* const tmp = std::getenv( "TMPDIR" );
			std::string pattern   = std::string( tmp != nullptr && *tmp ? tmp : "/tmp" ) + "/jqtest-log-XXXXXX";
			std::vector< char > buffer( pattern.begin(), pattern.end() );
			buffer.push_back( '\0' );
			if( mkdtemp( buffer.data() ) != nullptr )
			{
				madeLogParent = buffer.data();
				setenv( "JACQUARD_LOG_DIR", ( madeLogParent + "/it's the log" ).c_str(), 1 );
			}
		}
	}

	CGLContextObj context = createContext();
	if( context == nullptr )
	{
		std::fprintf( stderr, "could not create an OpenGL context\n" );
		return 1;
	}

	auto finish = [ & ]( int result ) {
		CGLSetCurrentContext( nullptr );
		CGLDestroyContext( context );
		return result;
	};

	if( !checks.empty() )
	{
		int failures = 0;
		for( const std::string& check : checks )
		{
			int result = 0;
			if( check == "--optimal" )
				result = runOptimal( perturb );
			else if( check == "--names" )
				result = runNames();
			else if( check == "--floats" )
				result = runFloats( width, height, perturb );
			else if( check == "--coverage" )
				result = runCoverage( width, height, perturb );
			else if( check == "--twill" )
				result = runTwill( width, height, perturb );
			else if( check == "--shuttle" )
				result = runShuttle( width, height, perturb );
			else if( check == "--distance" )
				result = runDistance( width, height, perturb );
			else if( check == "--resize" )
				result = runResize( width, height, perturb );
			else if( check == "--alpha" )
				result = runAlpha( width, height, perturb );
			else if( check == "--ties" )
				result = runTies( width, height, perturb );
			else if( check == "--readback" )
				result = runReadback( width, height, perturb );
			else if( check == "--glstate" )
				result = runGlState( width, height );
			else if( check == "--construct" )
			{
				result = runConstruct( width, height );
				//The folder main made for it, and the log InitGL wrote there.
				if( !madeLogParent.empty() )
				{
					const std::string path = diag::logPath();
					if( !path.empty() )
						::unlink( path.c_str() );
					::rmdir( ( madeLogParent + "/it's the log" ).c_str() );
					::rmdir( madeLogParent.c_str() );
				}
			}
			else if( check == "--negative" )
				result = runNegative( width, height );
			failures += result;
			std::printf( "\n" );

		}
		return finish( failures == 0 ? 0 : 1 );
	}

	if( wantBench )
		return finish( runBench( settings, frames < 10 ? 30 : frames ) );

	Session session;
	for( const std::string& setting : settings )
	{
		std::string error;
		if( applySetting( session.plugin, setting, error ) )
			continue;
		std::fprintf( stderr, "--set %s: %s\n", setting.c_str(), error.c_str() );
		return finish( 2 );
	}
	session.plugin.SetPerturbForTest( perturb );

	if( !session.begin( width, height ) )
		return finish( 1 );

	if( wantPipe )
	{
		//A reader that hangs up must end the take with exit 1 and a message,
		//not SIGPIPE's silent 141: write() then fails and the loop says so.
		std::signal( SIGPIPE, SIG_IGN );
		struct Automation
		{
			Track track;
			bool stepped;
		};
		std::map< unsigned int, Automation > automation;
		if( !scriptPath.empty() )
		{
			std::string error;
			const std::map< std::string, Track > tracks = loadScript( scriptPath, error );
			if( !error.empty() )
			{
				std::fprintf( stderr, "%s\n", error.c_str() );
				return finish( 2 );
			}
			for( const auto& entry : tracks )
			{
				const int index = indexOfParameter( session.plugin, entry.first );
				if( index < 0 )
				{
					std::fprintf( stderr, "script names '%s', which is not a parameter (try --list)\n", entry.first.c_str() );
					return finish( 2 );
				}
				automation[ static_cast< unsigned int >( index ) ] = { entry.second,
					                                                   stepsBetweenCues( session.plugin, static_cast< unsigned int >( index ) ) };
			}
		}

		Image frame( static_cast< size_t >( width ) * height * 4 );
		int status = 0;
		for( int index = 0;; ++index )
		{
			size_t got = 0;
			while( got < frame.size() )
			{
				const ssize_t n = read( STDIN_FILENO, frame.data() + got, frame.size() - got );
				if( n <= 0 )
					break;
				got += static_cast< size_t >( n );
			}
			//A partial frame at the end of a pipe is the end of the stream,
			//not a frame to render: the stream ends cleanly, and only whole
			//frames ever come out.
			if( got < frame.size() )
				break;

			//Through the plugin's own setter, so a cue moves the same thing an
			//operator's slider would.
			for( const auto& a : automation )
				session.plugin.SetFloatParameter( a.first, valueAt( a.second.track, index, a.second.stepped ) );

			if( index == failRenderAt || !session.render( index, frame ) )
			{
				std::fprintf( stderr, "render failed at frame %d\n", index );
				status = 1;
				break;
			}

			const Image out = session.readBack();
			size_t written  = 0;
			while( written < out.size() )
			{
				const ssize_t put = write( STDOUT_FILENO, out.data() + written, out.size() - written );
				if( put <= 0 )
					break;
				written += static_cast< size_t >( put );
			}
			//The reader has gone. Rendering on into a closed pipe is work
			//nobody will see, and a short frame on stdout is worse than none.
			if( written < out.size() )
			{
				std::fprintf( stderr, "stdout closed at frame %d\n", index );
				status = 1;
				break;
			}
		}

		session.end();
		return finish( status );
	}

	for( int frame = 0; frame < frames; ++frame )
	{
		Image pixels;
		if( sourceName == "noise" )
			pixels = buildNoise( width, height, 17u );
		else if( sourceName == "footage" )
			pixels = buildNoise( width, height, 1000u + static_cast< uint32_t >( frame ) );
		else if( sourceName == "figures" || sourceName == "disc" )
			pixels = buildGround( width, height, sourceName == "disc" );
		else if( sourceName == "grey" )
			pixels = buildFlat( width, height, 128, 128, 128 );
		else if( sourceName == "halves" )
		{
			pixels = buildFlat( width, height, 220, 30, 30 );
			for( int y = 0; y < height; ++y )
				for( int x = width / 2; x < width; ++x )
				{
					unsigned char* p = pixels.data() + ( static_cast< size_t >( y ) * width + x ) * 4;
					p[ 0 ] = 30;
					p[ 1 ] = 50;
					p[ 2 ] = 220;
				}
		}
		else
			pixels = buildCard( width, height, frame );
		if( !session.render( frame, pixels ) )
			return finish( 1 );
	}

	const Image image = session.readBack();
	const loom::Cloth& cloth = session.plugin.ClothForTest();
	std::printf( "shuttles (sRGB):" );
	for( const palette::Colour& c : session.plugin.ShuttlesForTest() )
		std::printf( " (%.2f %.2f %.2f)", palette::ToEncoded( c.r ), palette::ToEncoded( c.g ), palette::ToEncoded( c.b ) );
	std::printf( "\n" );
	if( std::getenv( "JQTEST_DEBUG" ) )
	{
		const std::vector< float >& m = session.plugin.MeansForTest();
		for( int j = 0; j < cloth.picks; ++j )
		{
			double r = 0, g = 0, b = 0;
			int lifted = 0;
			for( int i = 0; i < cloth.ends; ++i )
			{
				const float* t = m.data() + ( static_cast< size_t >( j ) * cloth.ends + i ) * 4;
				r += t[ 0 ];
				g += t[ 1 ];
				b += t[ 2 ];
				lifted += cloth.lift[ static_cast< size_t >( j ) * cloth.ends + i ];
			}
			std::printf( "pick %2d: weft %d, warp up %3d of %d, row mean (%.2f %.2f %.2f), left (%.2f %.2f %.2f)\n", j, cloth.weft[ static_cast< size_t >( j ) ],
			             lifted, cloth.ends, palette::ToEncoded( static_cast< float >( r / cloth.ends ) ), palette::ToEncoded( static_cast< float >( g / cloth.ends ) ),
			             palette::ToEncoded( static_cast< float >( b / cloth.ends ) ), palette::ToEncoded( m[ static_cast< size_t >( j ) * cloth.ends * 4 ] ),
			             palette::ToEncoded( m[ static_cast< size_t >( j ) * cloth.ends * 4 + 1 ] ), palette::ToEncoded( m[ static_cast< size_t >( j ) * cloth.ends * 4 + 2 ] ) );
		}
	}
	std::printf( "wrote %s (%dx%d, %d frames; %d ends x %d picks, CPU %.3f ms)\n", outPath.c_str(), width, height, frames, cloth.ends, cloth.picks,
	             session.plugin.CpuMillisecondsForTest() );
	session.end();

	if( !writePng( outPath, width, height, image ) )
	{
		std::fprintf( stderr, "could not write %s\n", outPath.c_str() );
		return finish( 1 );
	}
	return finish( 0 );
}
