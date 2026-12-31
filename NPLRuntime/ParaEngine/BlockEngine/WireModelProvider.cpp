//-----------------------------------------------------------------------------
// Class: Wire Model data provider
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Date:	2013.12
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "BlockConfig.h"
#include "BlockCommon.h"
#include "BlockChunk.h"
#include "BlockTemplate.h"
#include "WireModelProvider.h"

using namespace ParaEngine;
/** distance from vine model to surface */
#define WIRE_OFFGROUND_OFFSET  0.05f


namespace
{
	const int WIRE_FACE_COUNT = 6;
	const int WIRE_SIDE_FLOOR = 4;

	/** offset of each side, same order as the NPL block sides: -x, +x, -z, +z, -y, +y */
	const int s_sideOffset[WIRE_FACE_COUNT][3] = { { -1, 0, 0 },{ 1, 0, 0 },{ 0, 0, -1 },{ 0, 0, 1 },{ 0, -1, 0 },{ 0, 1, 0 } };

	/** sides at the minimum and maximum of the u and v axis of each face. */
	const int s_faceDirections[WIRE_FACE_COUNT][4] = {
		{ 2, 3, 4, 5 },{ 2, 3, 4, 5 },
		{ 0, 1, 4, 5 },{ 0, 1, 4, 5 },
		{ 0, 1, 2, 3 },{ 0, 1, 2, 3 },
	};

	inline int OppositeSide(int nSide) { return nSide ^ 1; }

	/** bit 0-3 of block data is power. */
	inline int GetWirePower(uint32 nData) { return (int)(nData & 0xf); }

	/** bit 4-9 of block data is attached sides. 0 means floor only. */
	inline int GetWireFaces(uint32 nData)
	{
		int nFaces = (int)((nData >> 4) & 0x3f);
		return nFaces == 0 ? (1 << WIRE_SIDE_FLOOR) : nFaces;
	}

	inline bool HasFace(int nFaces, int nSide) { return (nFaces & (1 << nSide)) != 0; }

	/** neighbor blocks around a wire */
	class CWireNeighbors
	{
	public:
		CWireNeighbors(Block** pBlocks, BlockTemplate* pWireTemplate) :m_pBlocks(pBlocks), m_pWireTemplate(pWireTemplate) {}

		/** get neighbor at one step in direction nSide1, and optionally another step in nSide2 */
		Block* GetBlock(int nSide1, int nSide2 = -1) const
		{
			int d[3] = { s_sideOffset[nSide1][0], s_sideOffset[nSide1][1], s_sideOffset[nSide1][2] };
			if (nSide2 >= 0)
			{
				for (int i = 0; i < 3; ++i)
					d[i] += s_sideOffset[nSide2][i];
			}
			// indexed by [x+1][y+1][z+1]
			static const int s_index[3][3][3] = {
				{ { -1, rbp_nXnY, -1 },{ rbp_nXnZ, rbp_nX, rbp_nXpZ },{ -1, rbp_nXpY, -1 } },
				{ { rbp_nYnZ, rbp_nY, rbp_nYpZ },{ rbp_nZ, rbp_center, rbp_pZ },{ rbp_pYnZ, rbp_pY, rbp_pYpZ } },
				{ { -1, rbp_pXnY, -1 },{ rbp_pXnZ, rbp_pX, rbp_pXpZ },{ -1, rbp_pXpY, -1 } },
			};
			int nIndex = s_index[d[0] + 1][d[1] + 1][d[2] + 1];
			return nIndex >= 0 ? m_pBlocks[nIndex] : NULL;
		}

		bool IsNormalCube(int nSide) const
		{
			Block* pBlock = GetBlock(nSide);
			return pBlock && pBlock->GetTemplate()->isBlockNormalCube();
		}

		bool IsWireWithFace(Block* pBlock, int nFace) const
		{
			return pBlock && pBlock->GetTemplate() == m_pWireTemplate && HasFace(GetWireFaces(pBlock->GetUserData()), nFace);
		}

		/** whether a floor wire goes up along the wall to another floor wire on top of the neighbor block. */
		bool IsClimbing(int nSide) const
		{
			return !IsNormalCube(5) && IsWireWithFace(GetBlock(nSide, 5), WIRE_SIDE_FLOOR);
		}

		/** whether the wire on nFace is connected towards nSide, excluding climbing. */
		bool IsConnected(int nFaces, int nFace, int nSide) const
		{
			if (HasFace(nFaces, nSide))
				return true;
			Block* pBlock = GetBlock(nSide);
			if (pBlock)
			{
				if (pBlock->GetTemplate() == m_pWireTemplate)
				{
					if (IsWireWithFace(pBlock, nFace))
						return true;
				}
				else if (pBlock->GetTemplate()->canProvidePower())
					return true;
			}
			if (!IsNormalCube(nSide))
			{
				Block* pCorner = GetBlock(nSide, nFace);
				return IsWireWithFace(pCorner, OppositeSide(nSide)) || (nFace == WIRE_SIDE_FLOOR && IsWireWithFace(pCorner, WIRE_SIDE_FLOOR));
			}
			return false;
		}
	private:
		Block** m_pBlocks;
		BlockTemplate* m_pWireTemplate;
	};

	/** get position on the given face. u,v are along the axis of s_faceDirections */
	Vector3 GetFacePosition(int nFace, float u, float v)
	{
		const float fDepth = (nFace & 1) ? (1 - WIRE_OFFGROUND_OFFSET) : WIRE_OFFGROUND_OFFSET;
		if (nFace < 2)
			return Vector3(fDepth, v, u);
		else if (nFace < 4)
			return Vector3(u, v, fDepth);
		else
			return Vector3(u, fDepth, v);
	}

	void SetWireFace(BlockVertexCompressed* vertices, int nFace, const bool isConnected[4], int nPower)
	{
		const float fOffset = WIRE_OFFGROUND_OFFSET;
		const bool isAlongU = isConnected[0] || isConnected[1];
		const bool isAlongV = isConnected[2] || isConnected[3];
		const bool isLine = isAlongU != isAlongV;

		float u1 = (isLine || isConnected[0]) ? 0 : 0.3f;
		float u2 = (isLine || isConnected[1]) ? 1 : 0.7f;
		float v1 = (isLine || isConnected[2]) ? 0 : 0.3f;
		float v2 = (isLine || isConnected[3]) ? 1 : 0.7f;

		// the line texture is along u, so rotate it by one vertex if the wire is along v.
		const int nFirst = (isLine && isAlongV) ? 1 : 0;
		vertices[nFirst].SetPosition(GetFacePosition(nFace, u1 - fOffset, v1 - fOffset));
		vertices[nFirst + 1].SetPosition(GetFacePosition(nFace, u2 + fOffset, v1 - fOffset));
		vertices[nFirst + 2].SetPosition(GetFacePosition(nFace, u2 + fOffset, v2 + fOffset));
		vertices[(nFirst + 3) % 4].SetPosition(GetFacePosition(nFace, u1 - fOffset, v2 + fOffset));

		// the texture has 2*2 tiles: left/right is off/on, top/bottom is cross/line
		const int nTileX = (nPower == 0) ? 0 : 1;
		const int nTileY = isLine ? 1 : 0;
		u1 = (u1 + nTileX) / 2.f;
		u2 = (u2 + nTileX) / 2.f;
		v1 = (v1 + nTileY) / 2.f;
		v2 = (v2 + nTileY) / 2.f;
		vertices[0].SetTexcoord(u1, v1);
		vertices[1].SetTexcoord(u2, v1);
		vertices[2].SetTexcoord(u2, v2);
		vertices[3].SetTexcoord(u1, v2);

		const unsigned char nStrength = (nPower == 0) ? 0xff : (unsigned char)(nPower * 16 + 15);
		const int* offset = s_sideOffset[OppositeSide(nFace)];
		for (int i = 0; i < 4; ++i)
		{
			vertices[i].SetNormal((float)offset[0], (float)offset[1], (float)offset[2]);
			vertices[i].SetColorStrength(nStrength);
		}
	}

	CShapeAABB GetFaceAABB(int nFace)
	{
		const float fSize = BlockConfig::g_blockSize;
		const float fThickness = 0.08f * fSize;
		Vector3 vMin(0, 0, 0), vMax(fSize, fSize, fSize);
		const int nAxis = (nFace < 2) ? 0 : ((nFace < 4) ? 2 : 1);
		if (nFace & 1)
			vMin[nAxis] = fSize - fThickness;
		else
			vMax[nAxis] = fThickness;
		CShapeAABB aabb;
		aabb.SetMinMax(vMin, vMax);
		return aabb;
	}
}

ParaEngine::CWireModelProvider::CWireModelProvider(BlockTemplate* pBlockTemplate) :IBlockModelProvider(pBlockTemplate)
{
	m_block_model.LoadModelByTexture(0);
	m_block_model.LoadModel("vine2");
	m_block_model.SetCategoryID(m_pBlockTemplate->GetCategoryID());
	m_block_model.SetUsingSelfLighting(true);
	m_block_model.SetUseAmbientOcclusion(false);
	// maximum number of faces, which is used to predict the vertex buffer size.
	m_block_model.SetFaceCount(WIRE_FACE_COUNT);
	m_block_model.SetAABB(Vector3(0, 0, 0), Vector3(BlockConfig::g_blockSize, 0.08f*BlockConfig::g_blockSize, BlockConfig::g_blockSize));
}

BlockModel& ParaEngine::CWireModelProvider::GetBlockModel(CBlockWorld* pBlockManager, uint16_t block_id, uint16_t bx, int16_t by, uint16_t bz, uint16_t nBlockData /*= 0*/, Block** neighborBlocks/*=NULL*/)
{
	// chunks may be built in several threads, so each thread has its own model.
	static thread_local BlockModel s_model;
	s_model.Clone(m_block_model);

	const int nFaces = GetWireFaces(nBlockData);
	if (neighborBlocks)
	{
		const CWireNeighbors neighbors(neighborBlocks, m_pBlockTemplate);
		const int nPower = GetWirePower(nBlockData);
		BlockVertexCompressed* vertices = s_model.GetVertices();
		int nFaceCount = 0;

		for (int nFace = 0; nFace < WIRE_FACE_COUNT; ++nFace)
		{
			if (!HasFace(nFaces, nFace))
				continue;
			bool isConnected[4];
			for (int i = 0; i < 4; ++i)
			{
				const int nSide = s_faceDirections[nFace][i];
				isConnected[i] = neighbors.IsConnected(nFaces, nFace, nSide);
				if (!isConnected[i] && nFace == WIRE_SIDE_FLOOR && neighbors.IsClimbing(nSide))
				{
					isConnected[i] = true;
					const bool isVertical[4] = { false, false, true, true };
					SetWireFace(vertices + (nFaceCount++) * 4, nSide, isVertical, nPower);
				}
			}
			SetWireFace(vertices + (nFaceCount++) * 4, nFace, isConnected, nPower);
		}
		s_model.SetFaceCount(nFaceCount);
	}
	else
	{
		CShapeAABB aabbs[WIRE_FACE_COUNT];
		const int nCount = GetPickingAABBs(nBlockData, aabbs, WIRE_FACE_COUNT);
		Vector3 vMin = aabbs[0].GetMin(), vMax = aabbs[0].GetMax();
		for (int i = 1; i < nCount; ++i)
		{
			vMin.makeFloor(aabbs[i].GetMin());
			vMax.makeCeil(aabbs[i].GetMax());
		}
		s_model.SetAABB(vMin, vMax);
	}
	return s_model;
}

int ParaEngine::CWireModelProvider::GetPickingAABBs(uint32 nBlockData, CShapeAABB* pOutAABBs, int nMaxCount)
{
	const int nFaces = GetWireFaces(nBlockData);
	int nCount = 0;
	for (int nFace = 0; nFace < WIRE_FACE_COUNT && nCount < nMaxCount; ++nFace)
	{
		if (HasFace(nFaces, nFace))
			pOutAABBs[nCount++] = GetFaceAABB(nFace);
	}
	return nCount;
}

BlockModel& ParaEngine::CWireModelProvider::GetBlockModel(int nIndex /*= 0*/)
{
	return m_block_model;
}
