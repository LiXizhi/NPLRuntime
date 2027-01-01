#include "ParaEngine.h"

#include "GLProgram.h"

#ifndef WIN32
#include <alloca.h>
#endif

#include "uthash.h"
#include "FileUtils.h"
#include <cctype>
#include <cstring>

using namespace ParaEngine;

namespace ParaEngine 
{
	static inline bool IsOpenGLActiveForProgram()
	{
		auto* dev = CGlobals::GetRenderDevice();
		return dev && dev->GetBackendType() == ERHIBackend::OpenGL;
	}

	typedef struct _hashUniformEntry
	{
		GLvoid*         value;       // value
		unsigned int    location;    // Key
		unsigned int    insertionIndex;
		UT_hash_handle  hh;          // hash entry
		unsigned int	size;
		GLenum			type;
		bool			dirty;
	} tHashUniformEntry;
}

const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_COLOR = "ShaderPositionTextureColor";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_COLOR_NO_MVP = "ShaderPositionTextureColor_noMVP";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_ALPHA_TEST = "ShaderPositionTextureColorAlphaTest";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_ALPHA_TEST_NO_MV = "ShaderPositionTextureColorAlphaTest_NoMV";
const char* GLProgram::SHADER_NAME_POSITION_COLOR = "ShaderPositionColor";
const char* GLProgram::SHADER_NAME_POSITION_COLOR_NO_MVP = "ShaderPositionColor_noMVP";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE = "ShaderPositionTexture";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_U_COLOR = "ShaderPositionTexture_uColor";
const char* GLProgram::SHADER_NAME_POSITION_TEXTURE_A8_COLOR = "ShaderPositionTextureA8Color";
const char* GLProgram::SHADER_NAME_POSITION_U_COLOR = "ShaderPosition_uColor";
const char* GLProgram::SHADER_NAME_POSITION_LENGTH_TEXTURE_COLOR = "ShaderPositionLengthTextureColor";

const char* GLProgram::SHADER_NAME_LABEL_DISTANCEFIELD_NORMAL = "ShaderLabelDFNormal";
const char* GLProgram::SHADER_NAME_LABEL_DISTANCEFIELD_GLOW = "ShaderLabelDFGlow";
const char* GLProgram::SHADER_NAME_LABEL_NORMAL = "ShaderLabelNormal";
const char* GLProgram::SHADER_NAME_LABEL_OUTLINE = "ShaderLabelOutline";

const char* GLProgram::SHADER_3D_POSITION = "Shader3DPosition";
const char* GLProgram::SHADER_3D_POSITION_TEXTURE = "Shader3DPositionTexture";
const char* GLProgram::SHADER_3D_SKINPOSITION_TEXTURE = "Shader3DSkinPositionTexture";


// Attribute names
const char* GLProgram::ATTRIBUTE_NAME_COLOR = "a_color";
const char* GLProgram::ATTRIBUTE_NAME_COLOR1 = "a_color2";
const char* GLProgram::ATTRIBUTE_NAME_POSITION = "a_position";
const char* GLProgram::ATTRIBUTE_NAME_TEX_COORD = "a_texCoord";
const char* GLProgram::ATTRIBUTE_NAME_TEX_COORD1 = "a_texCoord1";
const char* GLProgram::ATTRIBUTE_NAME_TEX_COORD2 = "a_texCoord2";
const char* GLProgram::ATTRIBUTE_NAME_TEX_COORD3 = "a_texCoord3";
const char* GLProgram::ATTRIBUTE_NAME_NORMAL = "a_normal";
const char* GLProgram::ATTRIBUTE_NAME_BLEND_WEIGHT = "a_blendWeight";
const char* GLProgram::ATTRIBUTE_NAME_BLEND_INDEX = "a_blendIndex";

GLProgram* GLProgram::createWithByteArrays(const GLchar* vShaderByteArray, const GLchar* fShaderByteArray)
{
	auto ret = new (std::nothrow) GLProgram();
	if (ret && ret->initWithByteArrays(vShaderByteArray, fShaderByteArray)) {
		ret->link();
		ret->updateUniforms();
		ret->AddToAutoReleasePool();
		return ret;
	}

	SAFE_DELETE(ret);
	return nullptr;
}

GLProgram* GLProgram::createWithFilenames(const std::string& vShaderFilename, const std::string& fShaderFilename)
{
	auto ret = new (std::nothrow) GLProgram();
	if (ret && ret->initWithFilenames(vShaderFilename, fShaderFilename)) {
		ret->link();
		ret->updateUniforms();
		ret->AddToAutoReleasePool();
		return ret;
	}

	SAFE_DELETE(ret);
	return nullptr;
}

uint8_t GLProgram::s_currentColorOutputMask = 0x1u;

GLProgram::GLProgram()
	: _program(0)
	, _vertShader(0)
	, _fragShader(0)
	, _hashForUniforms(nullptr)
	, _colorOutputMask(0x1u)
{
	memset(_builtInUniforms, 0, sizeof(_builtInUniforms));
}

GLProgram::~GLProgram()
{
	OUTPUT_LOG("%s %d deallocing GLProgram: %p", __FUNCTION__, __LINE__, this);

	if (IsOpenGLActiveForProgram())
	{
#ifdef PARA_ENABLE_OPENGL
		if (_vertShader)
		{
			glDeleteShader(_vertShader);
		}

		if (_fragShader)
		{
			glDeleteShader(_fragShader);
		}

		if (_program)
		{
			GL::deleteProgram(_program);
		}
#endif
	}

	_vertShader = _fragShader = 0;
	_program = 0;

	tHashUniformEntry *current_element, *tmp;

	// Purge uniform hash
	HASH_ITER(hh, _hashForUniforms, current_element, tmp)
	{
		HASH_DEL(_hashForUniforms, current_element);
		free(current_element->value);
		free(current_element);
	}
}

bool GLProgram::initWithByteArrays(const GLchar* vShaderByteArray, const GLchar* fShaderByteArray)
{
	_firstDirty = _lastDirty = nullptr;
	_colorOutputMask = 0x1u;
	if (fShaderByteArray)
	{
		if (strstr(fShaderByteArray, "gl_FragData[1]") != nullptr || strstr(fShaderByteArray, "_paraFragData1") != nullptr)
			_colorOutputMask |= 0x2u;
		if (strstr(fShaderByteArray, "gl_FragData[2]") != nullptr || strstr(fShaderByteArray, "_paraFragData2") != nullptr)
			_colorOutputMask |= 0x4u;
		if (strstr(fShaderByteArray, "gl_FragData[3]") != nullptr || strstr(fShaderByteArray, "_paraFragData3") != nullptr)
			_colorOutputMask |= 0x8u;
	}

	if (!IsOpenGLActiveForProgram())
	{
		_program = 0;
		_vertShader = _fragShader = 0;
		_hashForUniforms = nullptr;
		return true;
	}

#ifdef PARA_ENABLE_OPENGL
	_program = glCreateProgram();
	PE_CHECK_GL_ERROR_DEBUG();

	_vertShader = _fragShader = 0;

	if (vShaderByteArray)
	{
		if (!compileShader(&_vertShader, GL_VERTEX_SHADER, vShaderByteArray))
		{
			OUTPUT_LOG("ERROR: Failed to compile vertex shader");
			return false;
		}
	}

	// Create and compile fragment shader
	if (fShaderByteArray)
	{
		if (!compileShader(&_fragShader, GL_FRAGMENT_SHADER, fShaderByteArray))
		{
			OUTPUT_LOG("ERROR: Failed to compile fragment shader");
			return false;
		}
	}

	if (_vertShader)
	{
		glAttachShader(_program, _vertShader);
	}
	PE_CHECK_GL_ERROR_DEBUG();

	if (_fragShader)
	{
		glAttachShader(_program, _fragShader);
	}
	_hashForUniforms = nullptr;

	PE_CHECK_GL_ERROR_DEBUG();
#else
	(void)vShaderByteArray;
	(void)fShaderByteArray;
#endif

	return true;
}


bool GLProgram::initWithFilenames(const std::string &vShaderFilename, const std::string &fShaderFilename)
{
	std::string vertexSource = CFileUtils::GetStringFromFile(CFileUtils::GetFullPathForFilename(vShaderFilename));
	std::string fragmentSource = CFileUtils::GetStringFromFile(CFileUtils::GetFullPathForFilename(fShaderFilename));

	return initWithByteArrays(vertexSource.c_str(), fragmentSource.c_str());
}

void GLProgram::bindPredefinedVertexAttribs()
{
#ifdef PARA_ENABLE_OPENGL
	static const struct {
		const char *attributeName;
		int location;
	} attribute_locations[] =
	{
		{ GLProgram::ATTRIBUTE_NAME_POSITION, GLProgram::VERTEX_ATTRIB_POSITION },
		{ GLProgram::ATTRIBUTE_NAME_COLOR, GLProgram::VERTEX_ATTRIB_COLOR },
		{ GLProgram::ATTRIBUTE_NAME_COLOR1, GLProgram::VERTEX_ATTRIB_COLOR1 },
		{ GLProgram::ATTRIBUTE_NAME_TEX_COORD, GLProgram::VERTEX_ATTRIB_TEX_COORD },
		{ GLProgram::ATTRIBUTE_NAME_TEX_COORD1, GLProgram::VERTEX_ATTRIB_TEX_COORD1 },
		{ GLProgram::ATTRIBUTE_NAME_TEX_COORD2, GLProgram::VERTEX_ATTRIB_TEX_COORD2 },
		{ GLProgram::ATTRIBUTE_NAME_TEX_COORD3, GLProgram::VERTEX_ATTRIB_TEX_COORD3 },
		{ GLProgram::ATTRIBUTE_NAME_NORMAL, GLProgram::VERTEX_ATTRIB_NORMAL },
	};

	// Blend streams use fixed locations in the RHI vertex declaration. GLES2
	// devices can expose only the first eight attributes.
	GLint maxAttribs = 0;
	glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &maxAttribs);
	if (maxAttribs > VERTEX_ATTRIB_BLEND_INDEX)
	{
		glBindAttribLocation(_program, VERTEX_ATTRIB_BLEND_WEIGHT, ATTRIBUTE_NAME_BLEND_WEIGHT);
		glBindAttribLocation(_program, VERTEX_ATTRIB_BLEND_INDEX, ATTRIBUTE_NAME_BLEND_INDEX);
	}
	if (maxAttribs > 11)
		glBindAttribLocation(_program, 11, "a_tangent");
	if (maxAttribs > 12)
		glBindAttribLocation(_program, 12, "a_binormal");
	if (maxAttribs > 13)
		glBindAttribLocation(_program, 13, "a_texCoord4");
	if (maxAttribs > 14)
		glBindAttribLocation(_program, 14, "a_texCoord5");
	if (maxAttribs > 15)
		glBindAttribLocation(_program, 15, "a_texCoord6");

	const int size = sizeof(attribute_locations) / sizeof(attribute_locations[0]);

	for (int i = 0; i<size;i++) {
		glBindAttribLocation(_program, attribute_locations[i].location, attribute_locations[i].attributeName);
	}
#endif
}

void GLProgram::parseVertexAttribs()
{
	_vertexAttribs.clear();
#ifdef PARA_ENABLE_OPENGL
	// Query and store vertex attribute meta-data from the program.
	GLint activeAttributes;
	GLint length;
	glGetProgramiv(_program, GL_ACTIVE_ATTRIBUTES, &activeAttributes);
	if (activeAttributes > 0)
	{
		VertexAttrib attribute;

		glGetProgramiv(_program, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, &length);
		if (length > 0)
		{
			GLchar* attribName = (GLchar*)alloca(length + 1);

			for (int i = 0; i < activeAttributes; ++i)
			{
				// Query attribute info.
				glGetActiveAttrib(_program, i, length, nullptr, &attribute.size, &attribute.type, attribName);
				attribName[length] = '\0';
				attribute.name = std::string(attribName);

				// Query the pre-assigned attribute location
				attribute.index = glGetAttribLocation(_program, attribName);
				_vertexAttribs[attribute.name] = attribute;
			}
		}
	}
#endif
}

void GLProgram::parseUniforms()
{
	_userUniforms.clear();
#ifdef PARA_ENABLE_OPENGL
	// Query and store uniforms from the program.
	GLint activeUniforms;
	glGetProgramiv(_program, GL_ACTIVE_UNIFORMS, &activeUniforms);
	if (activeUniforms > 0)
	{
		GLint length;
		glGetProgramiv(_program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &length);
		if (length > 0)
		{
			Uniform uniform;

			GLchar* uniformName = (GLchar*)alloca(length + 1);

			for (int i = 0; i < activeUniforms; ++i)
			{
				// Query uniform info.
				glGetActiveUniform(_program, i, length, nullptr, &uniform.size, &uniform.type, uniformName);
				uniformName[length] = '\0';
				{
					// remove possible array '[]' from uniform name
					if (uniform.size > 1 && length > 3)
					{
						char* c = strrchr(uniformName, '[');
						if (c)
						{
							*c = '\0';
						}
					}
					uniform.name = std::string(uniformName);
					uniform.location = glGetUniformLocation(_program, uniformName);
					GLenum __gl_error_code = glGetError();
					if (__gl_error_code != GL_NO_ERROR)
					{
						OUTPUT_LOG("error: 0x%x %s", (int)__gl_error_code, uniformName);
					}

					//TODO:wangpeng assert(__gl_error_code == GL_NO_ERROR);

					_userUniforms[uniform.name] = uniform;
				}
			}
		}
	}
#endif
}

Uniform* GLProgram::getUniform(const std::string &name)
{
	const auto itr = _userUniforms.find(name);
	if (itr != _userUniforms.end())
		return &itr->second;
	return nullptr;
}

VertexAttrib* GLProgram::getVertexAttrib(const std::string &name)
{
	const auto itr = _vertexAttribs.find(name);
	if (itr != _vertexAttribs.end())
		return &itr->second;
	return nullptr;
}


#if defined(__APPLE__) && !defined(PARAENGINE_MOBILE)
	static void ReplaceGLIdentifier(std::string& text, const char* from, const char* to)
	{
		const size_t fromLen = std::strlen(from);
		const size_t toLen = std::strlen(to);
		for (size_t i = 0; i < text.size();)
		{
			const size_t pos = text.find(from, i);
			if (pos == std::string::npos)
				break;
			const bool leftOk = pos == 0 || !(std::isalnum(static_cast<unsigned char>(text[pos - 1])) || text[pos - 1] == '_');
			const bool rightOk = pos + fromLen >= text.size() || !(std::isalnum(static_cast<unsigned char>(text[pos + fromLen])) || text[pos + fromLen] == '_');
			if (leftOk && rightOk)
			{
				text.replace(pos, fromLen, to);
				i = pos + toLen;
			}
			else
			{
				i = pos + fromLen;
			}
		}
	}

	// macOS OpenGL 3.2/4.1 core profile rejects GLSL 1.20 (attribute/varying/gl_FragColor/gl_FragData).
	static std::string MakeCoreProfileShader(const char* source, GLenum type)
	{
		std::string raw(source);
		if (raw.find("#version 15") != std::string::npos
			|| raw.find("#version 3") != std::string::npos
			|| raw.find("#version 4") != std::string::npos)
			return raw;

		std::string extHeader;
		std::string text;
		text.reserve(raw.size());
		for (size_t lineStart = 0; lineStart < raw.size();)
		{
			const size_t eol = raw.find('\n', lineStart);
			const size_t lineEnd = (eol == std::string::npos) ? raw.size() : (eol + 1);
			std::string line = raw.substr(lineStart, lineEnd - lineStart);
			lineStart = lineEnd;

			const size_t firstNonWs = line.find_first_not_of(" \t\r");
			if (firstNonWs != std::string::npos)
			{
				if (line.compare(firstNonWs, 8, "#version") == 0)
					continue;
				if (line.compare(firstNonWs, 10, "#extension") == 0)
				{
					// Skip GLSL 1.20 extensions whose features are core in GLSL 3.30
					if (line.find("GL_ARB_shader_texture_lod") == std::string::npos
						&& line.find("GL_OES_standard_derivatives") == std::string::npos
						&& line.find("GL_EXT_shader_texture_lod") == std::string::npos
						&& line.find("GL_EXT_draw_buffers") == std::string::npos)
					{
						extHeader += line;
					}
					continue;
				}
			}
			text += line;
		}

		if (type == GL_VERTEX_SHADER)
		{
			ReplaceGLIdentifier(text, "attribute", "in");
			ReplaceGLIdentifier(text, "varying", "out");
		}
		else
		{
			ReplaceGLIdentifier(text, "varying", "in");
		}
		auto replaceCall = [&text](const char* from, const char* to) -> bool
		{
			const size_t fromLen = std::strlen(from);
			const size_t toLen = std::strlen(to);
			bool replaced = false;
			for (size_t i = 0; (i = text.find(from, i)) != std::string::npos; i += toLen)
			{
				text.replace(i, fromLen, to);
				replaced = true;
			}
			return replaced;
		};
		replaceCall("texture2DLodEXT(", "textureLod(");
		replaceCall("textureCubeLodEXT(", "textureLod(");
		replaceCall("texture2DProjLodEXT(", "textureProjLod(");
		replaceCall("texture2DGradEXT(", "textureGrad(");
		replaceCall("texture2DGradARB(", "textureGrad(");
		replaceCall("texture2DLod(", "textureLod(");
		replaceCall("textureCubeLod(", "textureLod(");
		replaceCall("texture2DProj(", "textureProj(");
		replaceCall("texture2D(", "texture(");
		replaceCall("textureCube(", "texture(");
		replaceCall("texture3D(", "texture(");

		std::string header = "#version 330\n" + extHeader;
		if (type == GL_FRAGMENT_SHADER)
		{
			bool usedOut[4] = { false, false, false, false };
			if (replaceCall("gl_FragData[0]", "_paraFragData0"))
				usedOut[0] = true;
			if (replaceCall("gl_FragData[1]", "_paraFragData1"))
				usedOut[1] = true;
			if (replaceCall("gl_FragData[2]", "_paraFragData2"))
				usedOut[2] = true;
			if (replaceCall("gl_FragData[3]", "_paraFragData3"))
				usedOut[3] = true;
			if (text.find("gl_FragColor") != std::string::npos)
			{
				usedOut[0] = true;
				header += "#define gl_FragColor _paraFragData0\n";
			}
			for (int i = 0; i < 4; ++i)
			{
				if (usedOut[i])
					header += "layout(location = " + std::to_string(i) + ") out vec4 _paraFragData" + std::to_string(i) + ";\n";
			}
		}
		return header + text;
	}
#endif

bool GLProgram::compileShader(GLuint * shader, GLenum type, const GLchar* source)
{
#ifdef PARA_ENABLE_OPENGL
	GLint status;

	if (!source)
	{
		return false;
	}

#if defined(__APPLE__) && !defined(PARAENGINE_MOBILE)
	const std::string coreSource = MakeCoreProfileShader(source, type);
	source = coreSource.c_str();
#endif

	const GLchar* pTrim = source;
	while (*pTrim == ' ' || *pTrim == '\t' || *pTrim == '\r' || *pTrim == '\n')
		++pTrim;
	const bool hasVersionDirective = (strncmp(pTrim, "#version", 8) == 0);

	*shader = glCreateShader(type);
	if (hasVersionDirective)
	{
#if defined(PARAENGINE_MOBILE) || defined(__EMSCRIPTEN__)
		if (strstr(pTrim, "precision ") != nullptr)
		{
			glShaderSource(*shader, 1, &pTrim, nullptr);
		}
		else
		{
			const GLchar* cur = pTrim;
			const GLchar* nl = strchr(cur, '\n');
			if (nl)
				cur = nl + 1;
			while (*cur != '\0')
			{
				const GLchar* lineTrim = cur;
				while (*lineTrim == ' ' || *lineTrim == '\t' || *lineTrim == '\r')
					++lineTrim;
				if (strncmp(lineTrim, "#extension", 10) == 0)
				{
					const GLchar* extNl = strchr(lineTrim, '\n');
					cur = extNl ? (extNl + 1) : (lineTrim + strlen(lineTrim));
				}
				else
				{
					break;
				}
			}
			std::string verHeader(pTrim, static_cast<size_t>(cur - pTrim));
			const GLchar* verSources[] = {
				verHeader.c_str(),
				"precision highp float;\n",
				cur,
			};
			glShaderSource(*shader, 3, verSources, nullptr);
		}
#else
		glShaderSource(*shader, 1, &pTrim, nullptr);
#endif
	}
	else
	{
		const GLchar *sources[] = {
#if defined(PARAENGINE_MOBILE)
			"precision highp float;\n"
#elif defined(__EMSCRIPTEN__) 
			"precision highp float;\n"
#endif
			"//\n",
			source,
		};
		glShaderSource(*shader, sizeof(sources) / sizeof(*sources), sources, nullptr);
	}
	glCompileShader(*shader);

	glGetShaderiv(*shader, GL_COMPILE_STATUS, &status);

	if (status != GL_TRUE)
	{
		OUTPUT_LOG("ERROR: Failed to compile shader:\n%s", source);

		if (type == GL_VERTEX_SHADER)
		{
			OUTPUT_LOG("VertexShaderError:\n %s", getVertexShaderLog().c_str());
		}
		else
		{
			OUTPUT_LOG("FragmentShaderError:\n %s", getFragmentShaderLog().c_str());
		}

		return false;
	}
	return (status == GL_TRUE);
#else
	(void)shader; (void)type; (void)source;
	return false;
#endif
}

GLint GLProgram::getAttribLocation(const std::string &attributeName) const
{
#ifdef PARA_ENABLE_OPENGL
	if (!IsOpenGLActiveForProgram() || !_program)
		return -1;
	return glGetAttribLocation(_program, attributeName.c_str());
#else
	(void)attributeName;
	return -1;
#endif
}

GLint GLProgram::getUniformLocation(const std::string &attributeName) const
{
#ifdef PARA_ENABLE_OPENGL
	if (!IsOpenGLActiveForProgram() || !_program)
		return -1;
	return glGetUniformLocation(_program, attributeName.c_str());
#else
	(void)attributeName;
	return -1;
#endif
}

void GLProgram::bindAttribLocation(const std::string &attributeName, GLuint index) const
{
#ifdef PARA_ENABLE_OPENGL
	if (!IsOpenGLActiveForProgram() || !_program)
		return;
	glBindAttribLocation(_program, index, attributeName.c_str());
#else
	(void)attributeName; (void)index;
#endif
}

void GLProgram::updateUniforms()
{
#ifdef PARA_ENABLE_OPENGL
	if (!IsOpenGLActiveForProgram() || !_program)
		return;

	_builtInUniforms[UNIFORM_SAMPLER0] = glGetUniformLocation(_program, "tex0Sampler");
	_builtInUniforms[UNIFORM_SAMPLER1] = glGetUniformLocation(_program, "tex1Sampler");
	_builtInUniforms[UNIFORM_SAMPLER2] = glGetUniformLocation(_program, "tex2Sampler");
	_builtInUniforms[UNIFORM_SAMPLER3] = glGetUniformLocation(_program, "tex3Sampler");

	this->use();

	// Since sample most probably won't change, set it to 0,1,2,3 now.
	if (_builtInUniforms[UNIFORM_SAMPLER0] != -1)
		setUniformLocationWith1i(_builtInUniforms[UNIFORM_SAMPLER0], 0);
	if (_builtInUniforms[UNIFORM_SAMPLER1] != -1)
		setUniformLocationWith1i(_builtInUniforms[UNIFORM_SAMPLER1], 1);
	if (_builtInUniforms[UNIFORM_SAMPLER2] != -1)
		setUniformLocationWith1i(_builtInUniforms[UNIFORM_SAMPLER2], 2);
	if (_builtInUniforms[UNIFORM_SAMPLER3] != -1)
		setUniformLocationWith1i(_builtInUniforms[UNIFORM_SAMPLER3], 3);

	// clear any glErrors created by any not found uniforms
	glGetError();
#endif
}

bool GLProgram::link()
{
	if (!IsOpenGLActiveForProgram())
		return true;

#ifdef PARA_ENABLE_OPENGL
	// Cannot link invalid program
	PE_ASSERT(_program != 0);


	GLint status = GL_TRUE;

	bindPredefinedVertexAttribs();

	glLinkProgram(_program);
	glGetProgramiv(_program, GL_LINK_STATUS, &status);

	if (status != GL_TRUE)
	{
		OUTPUT_LOG("ERROR: Failed to link GLProgram:\n%s\n", getProgramLog().c_str());
	}
	else
	{
		parseVertexAttribs();
		parseUniforms();
	}

	if (_vertShader)
	{
		glDeleteShader(_vertShader);
	}

	if (_fragShader)
	{
		glDeleteShader(_fragShader);
	}

	_vertShader = _fragShader = 0;

	return (status == GL_TRUE);
#else
	return true;
#endif
}

void GLProgram::use()
{
	s_currentColorOutputMask = _colorOutputMask;
	GL::useProgram(_program);
}

std::string GLProgram::logForOpenGLObject(GLuint object, GLInfoFunction infoFunc, GLLogFunction logFunc) const
{
#ifdef PARA_ENABLE_OPENGL
	std::string ret;
	GLint logLength = 0, charsWritten = 0;
	infoFunc(object, GL_INFO_LOG_LENGTH, &logLength);
	if (logLength < 1)
		return "";

	char *logBytes = (char*)malloc(logLength);
	logFunc(object, logLength, &charsWritten, logBytes);

	ret = logBytes;

	free(logBytes);
	return ret;
#else
	(void)object; (void)infoFunc; (void)logFunc;
	return "";
#endif
}

std::string GLProgram::getVertexShaderLog() const
{
#ifdef PARA_ENABLE_OPENGL
	return this->logForOpenGLObject(_vertShader, (GLInfoFunction)glGetShaderiv, (GLLogFunction)glGetShaderInfoLog);
#else
	return "";
#endif
}

std::string GLProgram::getFragmentShaderLog() const
{
#ifdef PARA_ENABLE_OPENGL
	return this->logForOpenGLObject(_fragShader, (GLInfoFunction)glGetShaderiv, (GLLogFunction)glGetShaderInfoLog);
#else
	return "";
#endif
}

std::string GLProgram::getProgramLog() const
{
#ifdef PARA_ENABLE_OPENGL
	return this->logForOpenGLObject(_program, (GLInfoFunction)glGetProgramiv, (GLLogFunction)glGetProgramInfoLog);
#else
	return "";
#endif
}

// Uniform cache

bool GLProgram::updateUniformLocation(GLint location, const GLvoid* data, unsigned int bytes, GLenum type, bool direct)
{
	if (location < 0 || !IsOpenGLActiveForProgram() || !_program)
	{
		return false;
	}

	tHashUniformEntry *element = nullptr;
	HASH_FIND_INT(_hashForUniforms, &location, element);
	if (!element)
	{
		element = (tHashUniformEntry*)malloc(sizeof(*element));
		element->location = location;
		element->insertionIndex = HASH_COUNT(_hashForUniforms);
		element->type = type;
		element->size = bytes;
		element->value = malloc(bytes);
		HASH_ADD_INT(_hashForUniforms, location, element);
	}
	else if (bytes != element->size)
	{
		element->value = realloc(element->value, bytes);
		element->size = bytes;
	}
	else if (memcmp(element->value, data, bytes) == 0)
	{
		return false;
	}

	memcpy(element->value, data, bytes);
	element->dirty = !direct;
	if (!direct)
	{
		if (!_firstDirty || element->insertionIndex < _firstDirty->insertionIndex)
			_firstDirty = element;
		if (!_lastDirty || element->insertionIndex > _lastDirty->insertionIndex)
			_lastDirty = element;
	}
	return true;
}

GLint GLProgram::getUniformLocationForName(const char* name) const
{
	if (!IsOpenGLActiveForProgram() || !_program)
		return -1;
#ifdef PARA_ENABLE_OPENGL
	// Invalid uniform name
	PE_ASSERT(name != nullptr);
	// Invalid operation. Cannot get uniform location when program is not initialized
	PE_ASSERT(_program != 0);

	auto ret = glGetUniformLocation(_program, name);
	PE_CHECK_GL_ERROR_DEBUG();
	return ret;
#else
	(void)name;
	return -1;
#endif
}

void GLProgram::setUniformLocationWith1i(GLint location, GLint i1, bool direct)
{
	bool updated = updateUniformLocation(location, &i1, sizeof(i1) * 1, GL_INT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform1i((GLint)location, i1);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith2i(GLint location, GLint i1, GLint i2, bool direct)
{
	GLint ints[2] = { i1,i2 };
	bool updated = updateUniformLocation(location, ints, sizeof(ints), GL_INT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform2i((GLint)location, i1, i2);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith3i(GLint location, GLint i1, GLint i2, GLint i3, bool direct)
{
	GLint ints[3] = { i1,i2,i3 };
	bool updated = updateUniformLocation(location, ints, sizeof(ints), GL_INT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform3i((GLint)location, i1, i2, i3);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith4i(GLint location, GLint i1, GLint i2, GLint i3, GLint i4, bool direct)
{
	GLint ints[4] = { i1,i2,i3,i4 };
	bool updated = updateUniformLocation(location, ints, sizeof(ints), GL_INT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform4i((GLint)location, i1, i2, i3, i4);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith2iv(GLint location, GLint* ints, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, ints, sizeof(int) * 2 * numberOfArrays, GL_INT_VEC2, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform2iv((GLint)location, (GLsizei)numberOfArrays, ints);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith3iv(GLint location, GLint* ints, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, ints, sizeof(int) * 3 * numberOfArrays, GL_INT_VEC3, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform3iv((GLint)location, (GLsizei)numberOfArrays, ints);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith4iv(GLint location, GLint* ints, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, ints, sizeof(int) * 4 * numberOfArrays, GL_INT_VEC4, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform4iv((GLint)location, (GLsizei)numberOfArrays, ints);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith1f(GLint location, GLfloat f1, bool direct)
{
	bool updated = updateUniformLocation(location, &f1, sizeof(f1) * 1, GL_FLOAT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform1f((GLint)location, f1);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith2f(GLint location, GLfloat f1, GLfloat f2, bool direct)
{
	GLfloat floats[2] = { f1,f2 };
	bool updated = updateUniformLocation(location, floats, sizeof(floats), GL_FLOAT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform2f((GLint)location, f1, f2);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith3f(GLint location, GLfloat f1, GLfloat f2, GLfloat f3, bool direct)
{
	GLfloat floats[3] = { f1,f2,f3 };
	bool updated = updateUniformLocation(location, floats, sizeof(floats), GL_FLOAT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform3f((GLint)location, f1, f2, f3);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith4f(GLint location, GLfloat f1, GLfloat f2, GLfloat f3, GLfloat f4, bool direct)
{
	GLfloat floats[4] = { f1,f2,f3,f4 };
	bool updated = updateUniformLocation(location, floats, sizeof(floats), GL_FLOAT, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform4f((GLint)location, f1, f2, f3, f4);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith2fv(GLint location, const GLfloat* floats, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, floats, sizeof(float) * 2 * numberOfArrays, GL_FLOAT_VEC2, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform2fv((GLint)location, (GLsizei)numberOfArrays, floats);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith3fv(GLint location, const GLfloat* floats, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, floats, sizeof(float) * 3 * numberOfArrays, GL_FLOAT_VEC3, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform3fv((GLint)location, (GLsizei)numberOfArrays, floats);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWith4fv(GLint location, const GLfloat* floats, unsigned int numberOfArrays, bool direct)
{
	bool updated = updateUniformLocation(location, floats, sizeof(float) * 4 * numberOfArrays, GL_FLOAT_VEC4, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniform4fv((GLint)location, (GLsizei)numberOfArrays, floats);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWithMatrix2fv(GLint location, const GLfloat* matrixArray, unsigned int numberOfMatrices, bool direct) {
	bool updated = updateUniformLocation(location, matrixArray, sizeof(float) * 4 * numberOfMatrices, GL_FLOAT_MAT2, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniformMatrix2fv((GLint)location, (GLsizei)numberOfMatrices, GL_FALSE, matrixArray);
		PE_CHECK_GL_ERROR_DEBUG(); 
	}
#else
	(void)updated;
#endif
}

void GLProgram::setUniformLocationWithMatrix3fv(GLint location, const GLfloat* matrixArray, unsigned int numberOfMatrices, bool direct) {
	bool updated = updateUniformLocation(location, matrixArray, sizeof(float) * 9 * numberOfMatrices, GL_FLOAT_MAT3, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniformMatrix3fv((GLint)location, (GLsizei)numberOfMatrices, GL_FALSE, matrixArray);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}


void GLProgram::setUniformLocationWithMatrix4fv(GLint location, const GLfloat* matrixArray, unsigned int numberOfMatrices, bool direct)
{
	bool updated = updateUniformLocation(location, matrixArray, sizeof(float) * 16 * numberOfMatrices, GL_FLOAT_MAT4, direct);

#ifdef PARA_ENABLE_OPENGL
	if (updated && direct)
	{
		glUniformMatrix4fv((GLint)location, (GLsizei)numberOfMatrices, GL_FALSE, matrixArray);
		PE_CHECK_GL_ERROR_DEBUG();
	}
#else
	(void)updated;
#endif
}

void GLProgram::commit()
{
	if (!_firstDirty || !IsOpenGLActiveForProgram() || !_program)
		return;

#ifdef PARA_ENABLE_OPENGL
	// Preserve insertion order for overlapping array locations. Entries outside
	// this range have no deferred writes, even when a direct write cancels one.
	auto* end = static_cast<tHashUniformEntry*>(_lastDirty->hh.next);
	for (auto* current_element = _firstDirty; current_element != end;
		current_element = static_cast<tHashUniformEntry*>(current_element->hh.next))
	{
		if (!current_element->dirty)
			continue;

		switch (current_element->type)
		{
			case GL_INT:
			{
				auto count = current_element->size / sizeof(GLint);

				if (count == 1)
				{
					// do not use GLint i = *((GLint*)current_element->value);
					// it may be crash on android
					GLint i;
					memcpy(&i, current_element->value, sizeof(GLint));
					glUniform1i(current_element->location, i);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 2)
				{
					GLint i[2];
					memcpy(i, current_element->value, sizeof(GLint) * 2);
					glUniform2i(current_element->location, i[0], i[1]);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 3)
				{
					GLint i[3];
					memcpy(i, current_element->value, sizeof(GLint) * 3);
					glUniform3i(current_element->location, i[0], i[1], i[2]);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 4)
				{
					GLint i[4];
					memcpy(i, current_element->value, sizeof(GLint) * 4);
					glUniform4i(current_element->location, i[0], i[1], i[2], i[3]);
					PE_CHECK_GL_ERROR_DEBUG();
				}

				break;
			}
			case GL_FLOAT:
			{
				auto count = current_element->size / sizeof(GLfloat);

				if (count == 1)
				{
					GLfloat i;
					memcpy(&i, current_element->value, sizeof(GLfloat));
					glUniform1f(current_element->location, i);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 2)
				{
					GLfloat i[2];
					memcpy(i, current_element->value, sizeof(GLfloat) * 2);
					glUniform2f(current_element->location, i[0], i[1]);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 3)
				{
					GLfloat i[3];
					memcpy(i, current_element->value, sizeof(GLfloat) * 3);
					glUniform3f(current_element->location, i[0], i[1], i[2]);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				else if (count == 4)
				{
					GLfloat i[4];
					memcpy(i, current_element->value, sizeof(GLfloat) * 4);
					glUniform4f(current_element->location, i[0], i[1], i[2], i[3]);
					PE_CHECK_GL_ERROR_DEBUG();
				}
				break;
			}

			case GL_FLOAT_VEC2:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 2);
				glUniform2fv(current_element->location, (GLsizei)count, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_FLOAT_VEC3:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 3);
				glUniform3fv(current_element->location, (GLsizei)count, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_FLOAT_VEC4:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 4);
				glUniform4fv(current_element->location, (GLsizei)count, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_INT_VEC2:
			{
				auto count = current_element->size / (sizeof(GLint) * 2);
				glUniform2iv(current_element->location, (GLsizei)count, (GLint*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_INT_VEC3:
			{
				auto count = current_element->size / (sizeof(GLint) * 3);
				glUniform3iv(current_element->location, (GLsizei)count, (GLint*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_INT_VEC4:
			{
				auto count = current_element->size / (sizeof(GLint) * 4);
				glUniform4iv(current_element->location, (GLsizei)count, (GLint*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_FLOAT_MAT2:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 4);
				glUniformMatrix2fv(current_element->location, (GLsizei)count, GL_FALSE, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_FLOAT_MAT3:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 9);
				glUniformMatrix3fv(current_element->location, (GLsizei)count, GL_FALSE, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

			case GL_FLOAT_MAT4:
			{
				auto count = current_element->size / (sizeof(GLfloat) * 16);
				glUniformMatrix4fv(current_element->location, (GLsizei)count, GL_FALSE, (GLfloat*)current_element->value);
				PE_CHECK_GL_ERROR_DEBUG();
				break;
			}

		default:
			break;
		}

		current_element->dirty = false;
	}
#endif

	_firstDirty = _lastDirty = nullptr;
}


void GLProgram::reset()
{
	_vertShader = _fragShader = 0;
	memset(_builtInUniforms, 0, sizeof(_builtInUniforms));


	// it is already deallocated by android
	//GL::deleteProgram(_program);
	_program = 0;


	tHashUniformEntry *current_element, *tmp;

	// Purge uniform hash
	HASH_ITER(hh, _hashForUniforms, current_element, tmp)
	{
		HASH_DEL(_hashForUniforms, current_element);
		free(current_element->value);
		free(current_element);
	}
	_hashForUniforms = nullptr;

	_firstDirty = _lastDirty = nullptr;
}
