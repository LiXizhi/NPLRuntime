#pragma once

#include "BlockModelProvider.h"

namespace ParaEngine
{

	/** for wires attached to any of the six faces of a cell.
	* block data: bit 0-3 is power, bit 4-9 is attached sides in the order of -x,+x,-z,+z,-y,+y. No side means floor only.
	*/
	class CWireModelProvider : public IBlockModelProvider
	{
	public:
		CWireModelProvider(BlockTemplate* pBlockTemplate);;
		virtual ~CWireModelProvider(){};

		virtual BlockModel& GetBlockModel(int nIndex = 0);
		virtual BlockModel& GetBlockModel(CBlockWorld* pBlockManager, uint16_t block_id, uint16_t bx, int16_t by, uint16_t bz, uint16_t nBlockData = 0, Block** neighborBlocks = NULL);
		virtual int GetPickingAABBs(uint32 nBlockData, CShapeAABB* pOutAABBs, int nMaxCount);
	private:
		BlockModel m_block_model;
	};

}