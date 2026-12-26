//                                                    
// ,--.   ,--.                                        
// `--'   |  ,---.     ,--,--.   ,--.  ,--.    ,---.  
// ,--.   |  .-.  |   ' ,-.  |    \  `'  /    (  .-'  
// |  |   |  | |  |   \ '-'  |     \    /     .-'  `) 
// `--'   `--' `--'    `--`--'      `--'      `----'  
//
//
// geometry.h
// gl4metal
//
// Created by ihavs on 24.12.26.
// 
#pragma once



#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>



#define GS_FIRST_RESERVED_SLOT 11
#define GS_ATTRIB_SLOT 11
#define GS_INDEX_SLOT 27
#define GS_PARAMS_SLOT 28





enum GeometryAttribType : uint32_t {
	GSAttribFloat = 0, GSAttribHalf, GSAttribByte, GSAttribUByte, GSAttribShort,
	GSAttribUShort, GSAttribInt, GSAttribUInt, GSAttribInt2101010, GSAttribUInt2101010
};
#define GS_FORMAT(type, components, normalized, bgra) \
	((uint32_t)(type) | ((uint32_t)(components) << 4) | ((normalized) ? 0x80u : 0u) | ((bgra) ? 0x100u : 0u))

	

struct GeometryDrawParams {
	uint32_t firstItem;
	uint32_t itemCount;
	uint32_t instanceFirst;
	uint32_t flags;
	uint32_t firstVertex;
	uint32_t pad[3];
	struct Attrib { uint32_t offset, stride, format, divisor; } attribs[16];
};



struct GeometryAttrib {
	std::string name;
	int vecsize = 4;
	bool isInteger = false, isUnsigned = false;
	int location = -1;
};





struct GeometryShaderInfo {
	uint32_t inputVertices = 3;
	uint32_t inputType = 0;
	uint32_t outputType = 0;
	uint32_t verticesOut = 0;
	uint32_t invocations = 1;
	uint32_t itemsPerGroup = 1;
	std::vector<GeometryAttrib> attribs;
};
bool buildGeometryEmulation(const std::string &vertexSource, const std::string &geometrySource,const std::string &fragmentSource, std::string &meshSource, std::string &newFragmentSource,GeometryShaderInfo &info, std::string &error);
bool assembleGeometryPrimitives(uint32_t mode, uint32_t inputType, const uint32_t *indices, size_t count,bool restart, uint32_t restartIndex, int32_t baseVertex, std::vector<uint32_t> &out);