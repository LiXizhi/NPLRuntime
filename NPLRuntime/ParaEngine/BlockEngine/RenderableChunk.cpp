//-----------------------------------------------------------------------------
// Class:	Renderable chunks
// Authors:	LiXizhi, Clayman
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2012.11.26
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include <boost/thread/tss.hpp>
#endif
#include "RenderableChunk.h"
#include "ParaVertexBufferPool.h"
#include "BlockRegion.h"
#include "BlockModel.h"
#include "BlockChunk.h"
#include "BlockWorld.h"
#include "BlockCommon.h"
#include "BlockTessellators.h"
#include "StyleGeometry.h"
#include "VertexFVF.h"
#include "ChunkVertexBuilderManager.h"
#include "ChunkUploadTrace.h"
#include "util/ParaTime.h"


namespace ParaEngine
{
	int RenderableChunk::s_nTotalRenderableChunks = 0;

	struct RenderableChunk::RetainedMesh
	{
		std::shared_ptr<RealWorldMeshCache> cache;
		std::list<RenderableChunk*>::iterator entry;
		std::vector<ParaVertexBuffer*> buffers;
		std::vector<BlockRenderTask*> tasks;
		std::unique_ptr<RayList> rays, activeRays;
		uint16_t mode = 0;
		int detailFaces = 0, activeDetailFaces = 0;
		size_t bytes = 0;
	};

	void RealWorldMeshCache::Trim(size_t target)
	{
		while (bytes > target && !age.empty())
		{
			// Prefer distant details over a block mesh still needed to finish
			// the current switch. Bound the search even on a long fly-through.
			auto* victim = age.front();
			if (target)
			{
				int remaining = 32;
				const int now = age.back()->GetRenderFrameCount();
				auto cost = [now](RenderableChunk* c) {
					if (now - c->GetRenderFrameCount() > 3) return -2;
					if (c->DetailPending()) return 3;
					if (!c->RealWorldFaces() && c->GetChunkViewDistance() > 3) return -1;
					return c->RealWorldFaces() ? 2 : 1;
				};
				for (auto* chunk : age)
				{
					if (cost(chunk) < cost(victim)) victim = chunk;
					if (cost(victim) < 0 || --remaining == 0) break;
				}
			}
			victim->DropCachedMesh();
		}
	}

	const RenderableChunk::RayList& RenderableChunk::RealWorldRays() const
	{
		static const RayList empty;
		return m_retained && m_retained->activeRays ? *m_retained->activeRays : empty;
	}

	int RenderableChunk::RealWorldFaces() const
	{
		return m_retained ? m_retained->activeDetailFaces : 0;
	}

	void RenderableChunk::DropCachedMesh(bool deviceLost)
	{
		if (!m_retained || !m_retained->bytes) return;
		auto& saved = *m_retained;
		saved.cache->age.erase(saved.entry);
		saved.cache->bytes -= saved.bytes;
		saved.bytes = 0;
		for (auto* task : saved.tasks) BlockRenderTask::ReleaseTask(task);
		if (!deviceLost)
		{
			auto* pool = GetVertexBufferPool();
			for (auto* buffer : saved.buffers) pool->ReleaseBuffer(buffer);
		}
		std::vector<BlockRenderTask*>().swap(saved.tasks);
		std::vector<ParaVertexBuffer*>().swap(saved.buffers);
		saved.rays.reset();
		saved.mode = saved.detailFaces = 0;
	}

	// Move the GPU buffers, their weak task references and ray geometry as
	// one unit. No buffer copies, model inference or uploads on a cache hit.
	void RenderableChunk::ExchangeMesh()
	{
		auto& saved = *m_retained;
		auto& cache = *saved.cache;
		if (saved.bytes)
		{
			cache.age.erase(saved.entry);
			cache.bytes -= saved.bytes;
		}
		std::swap(saved.mode, m_activeMode);
		std::swap(saved.detailFaces, saved.activeDetailFaces);
		saved.buffers.swap(m_vertexBuffers);
		saved.tasks.swap(m_renderTasks);
		saved.rays.swap(saved.activeRays);
		saved.bytes = sizeof(RetainedMesh) + saved.buffers.capacity() * sizeof(ParaVertexBuffer*)
			+ saved.tasks.capacity() * sizeof(BlockRenderTask*) + saved.tasks.size() * sizeof(BlockRenderTask);
		for (auto* buffer : saved.buffers) saved.bytes += buffer->GetBufferSize();
		if (saved.rays) saved.bytes += saved.rays->capacity() * sizeof(RayQuad);
		cache.bytes += saved.bytes;
		saved.entry = cache.age.insert(cache.age.end(), this);
		const size_t cap = cache.limit;
		if (saved.bytes > cap) DropCachedMesh();
		else cache.Trim(cap);
	}

	bool RenderableChunk::RestoreMeshIfReady(const BlockChunk& chunk)
	{
		if (!m_retained || !m_retained->bytes || GetChunkBuildState() != ChunkBuild_Ready)
			return false;
		auto* owner = m_pWorld ? m_pWorld->GetRegion(m_regionX, m_regionZ) : nullptr;
		if (IsDirty() || chunk.IsDirty() || !owner || owner->IsLocked())
		{
			DropCachedMesh();
			return false;
		}
		const int requested = m_detailMode.load(std::memory_order_relaxed);
		if (m_activeMode == requested || m_retained->mode != requested)
			return false;
		ExchangeMesh();
		++m_retained->cache->hits;
		m_totalFaceCount = 0;
		for (auto* task : m_renderTasks) m_totalFaceCount += task->GetPrimitiveCount()/2;
		m_nDelayedRebuildTick = 0;
		return true;
	}

	void RenderableChunk::PrepareMeshUpload()
	{
		if (!m_retained) return;
		// A rebuild triggered by data, neighbor or light dirtiness invalidates
		// both representations. Only a clean mode change may retain the old one.
		if (!m_pendingClean || IsDirty())
		{
			DropCachedMesh();
			return;
		}
		if ((m_activeMode == 0) != (m_pendingMode == 0) && !m_renderTasks.empty() && m_retained->cache->limit)
		{
			DropCachedMesh();
			ExchangeMesh();
		}
	}


	RenderableChunk::RenderableChunk()
		:m_pWorld(NULL), m_chunkBuildState(ChunkBuild_empty), m_nDelayedRebuildTick(0), m_nChunkViewDistance(0), m_nViewIndex(0), m_nRenderFrameCount(0), m_nLastVertexBufferBytes(0), m_dwShaderID(-1), m_cachedVisGraph(BlockChunk::kVisGraphAllConnected), m_cachedOpaqueLayerMask(0), m_bIsMainRenderer(true), m_bIsDirtyByBlockChange(true)
	{
		m_isDirty = true;
		m_regionX = -1;
		m_regionZ = -1;
		m_packedChunkID = 0;
		m_totalFaceCount = 0;
		s_nTotalRenderableChunks++;
	}

	RenderableChunk::~RenderableChunk()
	{
		WaitUntilChunkReady();
		ClearBuilderBuffer();
		DeleteDeviceObjects();
		--s_nTotalRenderableChunks;
	}


	bool RenderableChunk::ShouldRebuildRenderBuffer(CBlockWorld* pWorld, bool bNewBuffer /*= true*/, bool bUpdatedBuffer /*= true*/)
	{
		BlockRegion * pOwnerBlockRegion = pWorld->GetRegion(m_regionX, m_regionZ);
		if (!pOwnerBlockRegion || pOwnerBlockRegion->IsLocked())
			return false;
		else
			m_pWorld = pOwnerBlockRegion->GetBlockWorld();

		if (m_retryUploadAfterMs && GetTimeMS() < m_retryUploadAfterMs)
			return false;
		return ((bNewBuffer && m_isDirty) ||
			(bUpdatedBuffer && ((m_retained && DetailPending()) || pOwnerBlockRegion->IsChunkDirty(m_packedChunkID)))) && !IsBuildingBuffer();
	}

	bool RenderableChunk::RebuildRenderBuffer(CBlockWorld* pWorld, bool bAsyncMode)
	{
		BlockRegion * pOwnerBlockRegion = pWorld->GetRegion(m_regionX, m_regionZ);
		if (pOwnerBlockRegion && !pOwnerBlockRegion->IsLocked())
		{
			if (bAsyncMode)
			{
				return ChunkVertexBuilderManager::GetInstance().AddChunk(this);
			}
			else
			{
				BuildRenderGroup();
				m_isDirty = false;
				if (IsMainRenderer())
					pOwnerBlockRegion->SetChunkDirty(m_packedChunkID, false);
				UploadFromMemoryToDeviceBuffer();
				SetChunkBuildState(RenderableChunk::ChunkBuild_Ready);
				return true;
			}
		}
		return true;
	}


	void RenderableChunk::FillRenderQueue(CBlockWorld* pWorld, Vector3& renderOfs, float verticalOffset)
	{
		if (!HasRenderableMesh())
			return;

		BlockRegion * pOwnerBlockRegion = pWorld->GetRegion(m_regionX, m_regionZ);
		// if (!pOwnerBlockRegion || pOwnerBlockRegion->IsLocked())
		if (!pOwnerBlockRegion)  // we will render, even if it is locked. 
			return;
		else
			m_pWorld = pOwnerBlockRegion->GetBlockWorld();


		uint16_t maxDistValue = 0xfff;
		uint16_t dist = 0;
		bool bGroupByChunk = m_pWorld->IsGroupByChunkBeforeTexture();
		if (bGroupByChunk)
		{
			dist = (uint16_t)(std::min<int>)(GetViewIndex(), maxDistValue);
		}
		else
		{
			Uint16x3 eyeChunk = pWorld->GetEyeChunkId();
			Uint16x3 curChunk;
			UnpackChunkIndex(m_packedChunkID, curChunk.x, curChunk.y, curChunk.z);

			curChunk.x += pOwnerBlockRegion->m_minChunkId_ws.x;
			curChunk.z += pOwnerBlockRegion->m_minChunkId_ws.z;

			int16_t deltaX = (int16)eyeChunk.x - (int16)curChunk.x;
			int16_t deltaY = (int16)eyeChunk.y - (int16)curChunk.y;
			int16_t deltaZ = (int16)eyeChunk.z - (int16)curChunk.z;

			//pack distance as 12 bit value
			int32_t dist2 = deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ;

			int32_t maxDist2 = pWorld->GetActiveChunkDim() * pWorld->GetActiveChunkDim() * 3;
			float r = (float)dist2 / maxDist2;
			if (r > 1)
				r = 1;

			dist = (uint16_t)(r * maxDistValue);
		}

		for (size_t i = 0; i < m_renderTasks.size(); i++)
		{
			BlockRenderTask *task = m_renderTasks[i];
			uint16_t priority = BlockTemplate::g_maxRenderPriority - task->GetTemplate()->GetRenderPriority();

			if (task->GetTemplate()->GetRenderPass() == BlockRenderPass_AlphaBlended)
			{
				//invert distant for alpha blended object
				uint32_t renderOrder = ((maxDistValue - dist) << 16);
				renderOrder += (task->GetTemplateId() + (task->GetTemplate()->GetCategoryID() << 8));
				renderOrder += (priority << 28);
				task->SetRenderOrder(renderOrder);
			}
			else
			{
				uint32_t renderOrder = (priority << 28);
				if (bGroupByChunk)
				{
					renderOrder += (dist << 16);
					renderOrder += (task->GetTemplateId() + (task->GetTemplate()->GetCategoryID() << 8));
				}
				else
				{
					renderOrder += ((task->GetTemplateId() + (task->GetTemplate()->GetCategoryID() << 8)) << 12);
					renderOrder += dist;
				}
				task->SetRenderOrder(renderOrder);
			}

			pWorld->AddRenderTask(task);
		}
	}

	int32 RenderableChunk::GetTotalFaceCount() const
	{
		return m_totalFaceCount;
	}

	void RenderableChunk::SetRealWorldDetail(int mode, int distance, const std::shared_ptr<RealWorldMeshCache>& cache)
	{
		if (!m_retained)
		{
			if (!mode) return;
			m_retained.reset(new RetainedMesh);
			m_retained->cache = cache;
		}
		const int previous = m_detailMode.load(std::memory_order_relaxed);
		const int lod = previous > 0 ? previous : m_retained->mode;
		if (mode)
		{
			// Keep a one-section hysteresis band. Surface positions are the
			// same in both tiers, only small features change.
			int radius = (mode & RealWorld::High) ? 2 : 1;
			if (distance <= radius + ((lod & RealWorld::Near) ? 1 : 0))
				mode |= RealWorld::Near;
			if ((mode & RealWorld::Ray) && distance <= 2) mode |= RealWorld::Trace;
			// Only the trace radius needs additional CPU triangles.
			mode &= ~RealWorld::Ray;
		}
		if (previous == mode) return;
		m_detailMode = int16_t(mode);
		// Empty, fully occluded sections have no surfaces to convert.
		if (m_renderTasks.empty() && !IsDirty() && GetChunkBuildState() == ChunkBuild_Ready)
			m_activeMode = uint16_t(mode);
	}

	BlockRegion* RenderableChunk::GetPendingRegion() const
	{
		if (!m_pWorld || !m_pWorld->IsInBlockWorld())
			return nullptr;
		auto* region = m_pWorld->GetRegion(m_regionX, m_regionZ);
		if (!region || region->IsLocked() || region->DistantSource() != m_pendingSource)
			return nullptr;
		return region;
	}

	// Writers take world then region. Drop both in reverse order before
	// yielding, since the writer may clear or unload the entire region.
	struct RenderableChunk::BuildReadScope
	{
		RenderableChunk& render;
		Scoped_ReadLock<BlockReadWriteLock>* worldLock;
		int* yields;
		BlockRegion* region;
		const bool wasDirty;

		BuildReadScope(RenderableChunk& render, BlockRegion* owner,
			Scoped_ReadLock<BlockReadWriteLock>* worldLock, int* yields)
			: render(render), worldLock(worldLock), yields(yields), region(owner), wasDirty(render.IsDirty())
		{
			region->BeginRead();
		}
		BuildReadScope(const BuildReadScope&) = delete;
		BuildReadScope& operator=(const BuildReadScope&) = delete;
		~BuildReadScope()
		{
			if (region) region->EndRead();
		}

		bool YieldToWriter(BlockChunk* chunk)
		{
			if (!worldLock || !worldLock->mutex().HasWaitingWriters())
				return true;
			if (yields) ++*yields;
			region->EndRead();
			region = nullptr;
			worldLock->unlock();
			worldLock->lock();

			// Resolve by generation first. A new region or section may reuse
			// an old address, and a template import may edit one in place.
			if (!render.IsDirty() && render.GetChunkBuildState() == ChunkBuild_Rebuilding)
			{
				region = render.GetPendingRegion();
				if (region)
				{
					region->BeginRead();
					if (region->GetChunk(render.m_packedChunkID, false) == chunk)
					{
						if (chunk->MeshRevision() == render.m_pendingRevision)
							return true;
						render.m_pendingInterrupted = true;
						if (wasDirty)
						{
							// The upload queue skips dirty slots altogether.
							render.m_retryMesh = true;
							render.SetChunkDirty(true);
						}
						return false;
					}
				}
			}
			render.SetChunkDirty(true);
			return false;
		}
	};

	// Keep the original tessellator's face visibility, AO, texture routing and
	// lighting. Generated faces have variable counts, so flush by actual size
	// instead of allocating from each template's cube face count.
	void RenderableChunk::BuildRealWorld(BlockChunk* chunk, int mode, BuildReadScope* reads)
	{
		using namespace RealWorld;
		auto& tess = GetBlockTessellator();
		auto origin = chunk->m_minBlockId_ws;
		StyleBuilder builder;
		const bool style = styled(mode);
		std::vector<BlockVertexCompressed> batch;
		// Rounding a log exposes the previously culled top of its support.
		// Group these quads by the support's actual material, not by tree.
		struct RootBatch
		{
			BlockTemplate* block;
			uint16_t data;
			std::vector<BlockVertexCompressed> vertices;
		};
		std::vector<RootBatch> covers;
		const size_t capacity = 4 * BlockConfig::g_maxFaceCountPerBatch;
		batch.reserve((std::min)(capacity, size_t(4096)));
		auto flush = [&]() {
			if (batch.empty()) return true;
			int32 index = 0, faces = int32(batch.size()/4);
			auto buf = RequestMemoryBuffer(faces, &index);
			if (!buf.IsValid()) { SetChunkDirty(true); return false; }
			void* dest = nullptr;
			buf.Lock(&dest);
			memcpy(dest, batch.data(), batch.size()*sizeof(batch[0]));
			m_memoryBuffers[index].SetUsedSize(batch.size()*sizeof(batch[0]));
			buf.Unlock();
			batch.clear();
			return true;
		};

		for (auto group : GetInstanceGroups())
		{
			if (group->instances.empty()) break;
			BlockRenderTask* task = nullptr;
			const auto id = group->m_pTemplate->GetID();
			const Kind kind = classify(id);
			const bool plain = style && kind == Original;
			for (uint16_t packed : group->instances)
			{
				if (reads && !reads->YieldToWriter(chunk))
					return;
				BlockVertexCompressed* vertices = nullptr;
				int count = tess.TessellateBlock(chunk, packed, BLOCK_RENDER_FANCY_SHADER, &vertices, group->m_materialId);
				if (!count) continue;
				Uint16x3 pos;
				UnpackBlockIndex(packed, pos.x, pos.y, pos.z);
				Point base{float(pos.x),float(pos.y),float(pos.z)};
				builder.faces.clear();
				bool post = false;
				Block* support = nullptr;
				RootTile tile;
				const auto pass = group->m_pTemplate->GetRenderPass();
				if ((kind != Original || plain) && group->m_materialId <= 0 && !chunk->HasBlockMaterial(packed) &&
					!group->m_pTemplate->IsMatchAttribute(BlockTemplate::batt_twoTexture) &&
					(pass == BlockRenderPass_Opaque || (pass == BlockRenderPass_AlphaTest && (kind == Crown || kind == Pane))))
				{
					// A checkerboard of brick walls can otherwise amplify one
					// section into hundreds of thousands of bevels.
					int detail = m_pendingDetailFaces < 16384 ? mode : mode & ~Near;
					Cell cell{origin.x+pos.x,origin.y+pos.y,origin.z+pos.z,detail};
					Block* blocks[27] = {};
					chunk->QueryNeighborBlockData(pos,blocks);
					for (int i=0;i<27;++i)
					{
						const auto& d=BlockCommon::NeighborOfsTable[i];
						auto* adjacent = blocks[i] ? blocks[i]->GetTemplate() : nullptr;
						if (!adjacent) continue;
						int neighbor = adjacent->GetID();
						// Match the unmodified edge of painted or layered
						// ground and logs, including across section boundaries.
						bool below = kind==Bark && !d.x && d.y==-1 && !d.z && terrain(classify(neighbor));
						if (below || (terrain(kind) && terrain(classify(neighbor))) ||
							(kind==Bark && classify(neighbor)==Bark))
						{
							auto index = m_pWorld->GetBlockIndex(cell.x+d.x, cell.y+d.y, cell.z+d.z, false);
							if (adjacent->GetRenderPass()!=BlockRenderPass_Opaque || adjacent->IsMatchAttribute(BlockTemplate::batt_twoTexture)
								|| (index.m_pChunk && index.m_pChunk->HasBlockMaterial(index.m_nChunkBlockIndex)))
								neighbor = -1;
						}
						if (below && neighbor>0)
						{
							// Match the atlas transform of TessellateStdCube. A painted,
							// layered or non-cube support keeps a square contact instead.
							auto data=blocks[i]->GetUserData();
							auto& model=adjacent->GetBlockModelByData(data);
							int size=1,u=0,v=0;
							if (adjacent->IsMatchAttribute(BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling))
							{
								size=(std::max)(1,int(adjacent->getTileSize()));
								bool spatial=adjacent->IsMatchAttribute(BlockTemplate::batt_pos_tiling);
								u=spatial ? pos.x%size : data%size;
								v=spatial ? pos.z%size : data/size;
							}
							if (model.GetFaceCount()>0 && tile.read(model.GetVerticesConst(),model.GetFaceCount(),size,u,v))
								support=blocks[i];
							else neighbor=-1;
						}
						cell.at(d.x,d.y,d.z) = neighbor;
					}
					cell.at(0,0,0)=id;
					post=cell.timberPost();
					auto source = [&](int f) {
						Quad q{};
						for (int j=0;j<4;++j)
						{
							auto& v=vertices[4*f+j];
							q.p[j]=Point{v.position[0],v.position[1],v.position[2]}-base;
							q.n[j]={v.normal[0],v.normal[1],v.normal[2]};
						}
						return q;
					};
					if (style) builder.build(cell,count,source);
					else builder.Builder::build(cell,count,source);
				}
				const bool generated=!builder.faces.empty();
				TrunkLight lighting;
				const bool trunk=generated && kind==Bark && builder.faces.front().mix[0];
				if (trunk) lighting.gather(vertices,count*4,base);
				int faces=generated ? int(builder.faces.size()) : count;
				// Reserve an entire cell or leave it to the block tracer.
				bool trace = (mode & Trace) && (!m_pendingRays || m_pendingRays->size() + faces <= 16384);
				for (int i=0;i<faces;++i)
				{
					const bool cover = trunk && support && terrain(builder.faces[i].kind);
					if (batch.size()==capacity)
					{
						if (!flush()) return;
						task=nullptr;
					}
					if (!cover && !task)
					{
						task=BlockRenderTask::CreateTask();
						task->Init(group->m_pTemplate, group->m_blockData, uint32_t(batch.size()), origin, int(m_memoryBuffers.size()));
						task->SetMaterialId(group->m_materialId);
						m_builder_tasks.push_back(task);
					}
					if (!cover) task->AddRectFace(1);
					if (!generated)
					{
						batch.insert(batch.end(),vertices+4*i,vertices+4*i+4);
						continue;
					}
					const auto& q=builder.faces[i];
					++m_pendingDetailFaces;
					auto* dest=&batch;
					uint32_t diffuse=0xffffffff;
					if (cover)
					{
						auto* block=support->GetTemplate();
						diffuse=block->GetDiffuseColor(support->GetUserData());
						uint16_t data=block->HasColorData() ? 0 : uint16_t(support->GetUserData());
						auto it=std::find_if(covers.begin(),covers.end(),[&](const RootBatch& b) {
							return b.block==block && b.data==data;
						});
						if (it==covers.end())
						{
							covers.push_back({block,data,{}});
							it=covers.end()-1;
						}
						dest=&it->vertices;
					}
					const bool opaque=group->m_pTemplate->GetRenderPass()==BlockRenderPass_Opaque;
					RayQuad* ray=nullptr;
					if (trace && opaque && !herb(q.kind))
					{
						if (!m_pendingRays) m_pendingRays.reset(new RayList);
						m_pendingRays->emplace_back();
						ray=&m_pendingRays->back();
						ray->source=packed;
						ray->rgb=tint(q.kind,mode,cover ? support->GetTemplate()->GetBlockColor(support->GetUserData())
							: group->m_pTemplate->GetBlockColor(group->m_blockData));
						ray->face=uint8_t(dominant(q.n[0]));
					}
					bool blend=(kind==Brick || kind==Stone || kind==Board || kind==Pane || terrain(kind))
						&& id!=101 && id!=160 && (q.kind==kind || herb(q.kind) || q.kind==Trim || q.kind==Beam ||
							q.kind==Gravel || q.kind==Soil);
					Point start{},u{},vAxis{};
					uint32_t light[4]={};
					if (blend)
					{
						auto* src=vertices+4*q.source;
						auto point=[&](int k){auto p=src[k].position; return Point{p[0],p[1],p[2]};};
						start=point(0);
						u=point(1)-start;
						vAxis=point(3)-start;
						for(int k=0;k<4;++k) light[k]=src[k].color;
					}
					for (int j=0;j<4;++j)
					{
						auto v=vertices[4*q.source+j];
						const Point p=q.p[j]+base;
						if (trunk) v.color=lighting.sample(q.p[j]);
						else if (blend) v.color=faceLight(light,dot(p-start,u),dot(p-start,vAxis));
						v.SetPosition(p.x,p.y,p.z);
						v.SetNormal(q.n[j].x,q.n[j].y,q.n[j].z);
						if (opaque || q.kind==Pane || q.kind==Crown || q.kind==Trim)
						{
							int flags=(mode & (Semantics|Geometry)) ? 32 : (mode & Grid) ? 64 : 0;
							if ((q.kind==Crown && id==91) || post) flags|=128; // spruce or vertical timber
							// The back face reverses winding. Keep the same leaf
							// cutout at a given point when viewed from either side.
							int corner = q.reverse ? 3-j : j;
							bool earth=q.kind==Grass || q.kind==Soil || q.kind==Sand;
							if ((earth || herb(q.kind)) && (mode & Autumn)) flags|=128;
							if (kind==Pane && q.variation) flags|=128; // narrow shopfront mullions
							if (q.kind==Crown) flags=(flags&~64)|((mode & Autumn) ? 64 : 0);
							const uint16_t mix=!q.hasFaceUV && (earth || q.kind==Crown || q.kind==Frond || builtSurface(q.kind)) ? q.mix[j] : cardUV(corner);
							auto* src=vertices+4*q.source;
							PackedUV st=groundUV(q.patch,corner);
							if (q.hasFaceUV)
								st=StyleBuilder::facePoint(q,j);
							else if (blend && (!terrain(q.kind) || herb(q.kind)))
								st={dot(p-start,u),dot(p-start,vAxis)};
							else if(q.kind==Crown)
								st={1.f-(mix%128)/127.f,(mix/128)/127.f};
							else if(q.kind==Lantern && q.mix[0])
								st={(q.mix[j]/128)/127.f,(q.mix[j]%128)/127.f};
							auto original=faceUV(src,st.x,st.y);
							if (cover)
							{
								original=tile.uv[j];
								v.SetCategoryID(support->GetTemplate()->GetCategoryID());
								v.SetBlockColor(diffuse==0xffffffff ? tile.color[j] : diffuse);
							}
							else if (q.kind==Roof && q.variation)
							{
								float s=(q.mix[j]/128)/127.f,t=(q.mix[j]%128)/127.f;
								if (group->m_pTemplate->IsMatchAttribute(BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling |
									BlockTemplate::batt_threeSideTex | BlockTemplate::batt_fourSideTex | BlockTemplate::batt_sixSideTex))
									original=faceUV(src,1.f-t,s);
								else
									original={s,t};
							}
							else if (q.kind==Bark && q.mix[0])
							{
								// The first exposed face can be an end cap. Read bark
								// from the side tile of a standard three-face log.
								float s=(q.mix[j]/128)/127.f,t=(q.mix[j]%128)/127.f;
								if (group->m_pTemplate->IsMatchAttribute(BlockTemplate::batt_threeSideTex)
									&& !group->m_pTemplate->IsMatchAttribute(BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling))
									original={.005f+.49f*s,.505f+.49f*t};
								else
									original=faceUV(src,t,s);
							}
							const auto packedUV=packUV(int(q.kind)+flags,mix,original.x,original.y);
							v.SetTexcoord(packedUV.x,packedUV.y);
							v.SetBlockColor((uint32_t(q.variation)<<24)|tint(q.kind,mode,v.color2));
							// Reconstructed slopes already have continuous normals.
							// Retain some voxel occlusion, soften the dark stair edges.
							if (earth || q.kind==Rock || q.kind==Gravel)
								v.SetColorStrength(uint8_t(153+(v.color>>24)*2/5));
							if (q.kind==Trim && opaque) { v.SetCategoryID(0); v.color &= 0xffff00ffu; }
							if (herb(q.kind)) v.SetCategoryID(31);
							if (q.kind==Crown)
							{
								v.SetCategoryID(18);
								// Block AO otherwise blacks out the inside of layered sprays.
								v.SetColorStrength(uint8_t(104+(v.color>>24)*151/255));
							}
						}
						if (ray) std::copy_n(v.position,3,ray->xyz+j*3);
						dest->push_back(v);
					}
				}
			}
		}
		for (auto& cover : covers)
		{
			auto it=cover.vertices.begin();
			while (it!=cover.vertices.end())
			{
				if (batch.size()==capacity && !flush()) return;
				auto n=(std::min)(capacity-batch.size(),size_t(cover.vertices.end()-it));
				auto* task=BlockRenderTask::CreateTask();
				task->Init(cover.block,cover.data,uint32_t(batch.size()),origin,int(m_memoryBuffers.size()));
				task->SetMaterialId(-1);
				task->AddRectFace(int(n/4));
				m_builder_tasks.push_back(task);
				batch.insert(batch.end(),it,it+n);
				it+=n;
			}
		}
		flush();
	}

	void RenderableChunk::BuildRenderGroup()
	{
		if (!m_pWorld)
			return;

		BlockRegion * pOwnerBlockRegion = m_pWorld->GetRegion(m_regionX, m_regionZ);
		if (!pOwnerBlockRegion)
			return;

		ClearBuilderBuffer();
		const int requested = m_detailMode.load();
		m_pendingClean = requested >= 0 && !IsDirty() && !pOwnerBlockRegion->IsChunkDirty(m_packedChunkID);
		BlockChunk* pChunk = pOwnerBlockRegion->GetChunk(m_packedChunkID, false);
		if (!pChunk)
		{
			m_cachedVisGraph = BlockChunk::kVisGraphAllConnected;
			m_cachedOpaqueLayerMask = 0;
			return;
		}
		m_cachedVisGraph = pChunk->GetRenderVisibilityGraph();
		m_cachedOpaqueLayerMask = pChunk->GetOpaqueLayerMask();

		//------------------------------------------------------------------------
		//fill instance group
		m_pendingMode = uint16_t((std::max)(0, requested));
		ResetInstanceGroups();
		int32 totalFaceCount = BuildInstanceGroupsByIdAndData(pChunk);

		if (totalFaceCount <= 0)
			return;

		SortAndMergeInstanceGroupsByTexture();

		//----------------------------------------------------------
		//2.create staging memory buffer; UploadFromMemoryToDeviceBuffer allocates compact GPU VB
		BlockRenderMethod dwShaderID = (BlockRenderMethod)GetShaderID();

		const int detail = m_pendingMode;
		if (detail && dwShaderID == BLOCK_RENDER_FANCY_SHADER)
		{
			BuildRealWorld(pChunk, detail, nullptr);
			return;
		}
		int32 nFaceCountCompleted = 0;

		const int32 maxFaceCountPerBatch = BlockConfig::g_maxFaceCountPerBatch;

		BlockGeneralTessellator& tessellator = GetBlockTessellator();
		//-------------------------------------------------------------
		//3.fill buffer

		int32 nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
		int32 nMemoryBufferIndex = 0;
		ParaVertexBuffer memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);
		if (!memoryBuffer.IsValid())
			return;
		BlockVertexCompressed* pVertices = NULL;
		memoryBuffer.Lock((void**)&pVertices);
		uint32_t vertexOffset = 0;

		std::vector<InstanceGroup* >& instanceGroups = GetInstanceGroups();

		int nSize = (int)instanceGroups.size();
		InstanceGroup* pInstGroup = NULL;
		InstanceGroup* pLastInstGroup = NULL;
		BlockRenderTask *pTask = NULL;
		for (int i = 0; (i < nSize && (pInstGroup = instanceGroups[i])->instances.size()>0); i++)
		{
			BlockTemplate* pTemplate = pInstGroup->m_pTemplate;
			uint32_t nBlockData = pInstGroup->m_blockData;
			int32_t materialId = pInstGroup->m_materialId;
			std::vector<uint16_t>& instanceGroup = pInstGroup->instances;
			uint32 groupSize = instanceGroup.size();
			uint32 instCount = groupSize;
			int nMaxFaceCountPerInstance = pTemplate->GetBlockModelByData(nBlockData).GetFaceCount();

			if (nFreeFaceCountInVertexBuffer < (int32)pInstGroup->GetFaceCount())
			{
				if (nFreeFaceCountInVertexBuffer < (maxFaceCountPerBatch*0.1))
				{
					m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
					memoryBuffer.Unlock();
					nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
					memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);
					if (!memoryBuffer.IsValid())
						return;
					memoryBuffer.Lock((void**)&pVertices);
					vertexOffset = 0;
					pLastInstGroup = NULL;
				}
				if (nFreeFaceCountInVertexBuffer < (int32)pInstGroup->GetFaceCount())
				{
					instCount = nFreeFaceCountInVertexBuffer / nMaxFaceCountPerInstance;
				}
				else
				{
					instCount = groupSize;
				}
			}

			//add render task
			if (!pTask || !(pInstGroup->CanShareRenderBufferWith(pLastInstGroup)))
			{
				pTask = BlockRenderTask::CreateTask();
				pTask->Init(pTemplate, nBlockData, vertexOffset, pChunk->m_minBlockId_ws, nMemoryBufferIndex);
				pTask->SetMaterialId(materialId);
				m_builder_tasks.push_back(pTask);
				pLastInstGroup = pInstGroup;
			}

			int32 batchInstCount = 0;
			int32 unprocessedInstCount = groupSize;
			for (int inst = 0; inst < (int)groupSize; inst++)
			{
				//start a new one if instances can't fit into one batch
				batchInstCount++;
				if (nFreeFaceCountInVertexBuffer < nMaxFaceCountPerInstance)
				{
					m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
					memoryBuffer.Unlock();
					nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
					memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);
					if (!memoryBuffer.IsValid())
						return;
					memoryBuffer.Lock((void**)&pVertices);
					vertexOffset = 0;

					if (nFreeFaceCountInVertexBuffer < unprocessedInstCount*nMaxFaceCountPerInstance)
					{
						instCount = nFreeFaceCountInVertexBuffer / nMaxFaceCountPerInstance;
					}
					else
					{
						instCount = unprocessedInstCount;
					}
					pTask = BlockRenderTask::CreateTask();
					pTask->Init(pTemplate, nBlockData, vertexOffset, pChunk->m_minBlockId_ws, nMemoryBufferIndex);
					pTask->SetMaterialId(materialId);
					m_builder_tasks.push_back(pTask);
					pLastInstGroup = pInstGroup;

					batchInstCount = 1;
				}

				//--------------------------------------------------------------
				// assemble block model data
				//--------------------------------------------------------------
				BlockVertexCompressed* pBlockModelVertices = NULL;
				unprocessedInstCount--;
				int32 nFaceCount = tessellator.TessellateBlock(pChunk, instanceGroup[inst], dwShaderID, &pBlockModelVertices, materialId);
				if (nFaceCount > 0)
				{
					int32 nVertexCount = nFaceCount * 4;
					if (nFreeFaceCountInVertexBuffer >= nFaceCount)
					{
						memcpy(pVertices, pBlockModelVertices, sizeof(BlockVertexCompressed)*nVertexCount);
						pVertices += nVertexCount;
						vertexOffset += nVertexCount;

						nFaceCountCompleted += nFaceCount;
						pTask->AddRectFace(nFaceCount);
						nFreeFaceCountInVertexBuffer -= nFaceCount;
					}
					else
					{
						// this could happen when block changes when we are still processing it
						OUTPUT_LOG("fatal error: not enough face count in vertex buffer. \n");
					}
				}
			}
		}
		m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
		memoryBuffer.Unlock();

	}

	void RenderableChunk::OnLeaveWorld()
	{
		DeleteDeviceObjects();
		m_retained.reset();
		m_detailMode = -1;
		ClearBuilderBuffer();
		Reset();
	}

	void RenderableChunk::DeleteDeviceObjects()
	{
		DropCachedMesh();
		ClearRenderTasks();
		ReleaseVertexBuffers();
	}

	void RenderableChunk::RendererRecreated()
	{
		DropCachedMesh(true);
		ResetActiveDetail();
		ClearRenderTasks();
		m_vertexBuffers.clear();
	}

	void RenderableChunk::ReuseChunk(BlockRegion* pOwnerBlockRegion, int32_t packedChunkId_rs)
	{
		ClearChunkData();
		m_nLastVertexBufferBytes = 0;
		if (pOwnerBlockRegion)
		{
			m_regionX = pOwnerBlockRegion->GetRegionX();
			m_regionZ = pOwnerBlockRegion->GetRegionZ();
			m_pWorld = pOwnerBlockRegion->GetBlockWorld();
		}
		else
		{
			m_regionX = -1;
			m_regionZ = -1;
			m_pWorld = NULL;
		}
		m_packedChunkID = packedChunkId_rs;

		if (pOwnerBlockRegion == nullptr || packedChunkId_rs == -1)
		{
			return;
		}

		Uint16x3 chunkId_rs;
		UnpackChunkIndex(m_packedChunkID, chunkId_rs.x, chunkId_rs.y, chunkId_rs.z);

		Uint16x3 minRegionBlockId = pOwnerBlockRegion->m_minBlockId_ws;
		const auto& coordinates = pOwnerBlockRegion->GetBlockWorld()->GetCoordinates();
		Vector3 vMinWorld(minRegionBlockId.x + chunkId_rs.x * 16,
			chunkId_rs.y * 16, minRegionBlockId.z + chunkId_rs.z * 16);
		if (!coordinates.IsUnit())
		{
			// Preserve legacy rounding at region and chunk boundaries.
			vMinWorld.x = minRegionBlockId.x * coordinates.BlockSize() + chunkId_rs.x * coordinates.ChunkSize();
			vMinWorld.y = chunkId_rs.y * coordinates.ChunkSize() + coordinates.offsetY;
			vMinWorld.z = minRegionBlockId.z * coordinates.BlockSize() + chunkId_rs.z * coordinates.ChunkSize();
		}
		const Vector3 vMaxWorld = vMinWorld + Vector3::UNIT_SCALE * coordinates.ChunkSize();

		m_pShapeAABB.SetMinMax(vMinWorld, vMaxWorld);
		if (!pOwnerBlockRegion->IsLocked())
		{
			BlockChunk* pChunk = pOwnerBlockRegion->GetChunk(m_packedChunkID, false);
			if (pChunk)
			{
				m_cachedVisGraph = pChunk->GetRenderVisibilityGraph();
				m_cachedOpaqueLayerMask = pChunk->GetOpaqueLayerMask();
			}
		}
	}

	void RenderableChunk::Reset()
	{
		m_regionX = -1;
		m_regionZ = -1;
		m_isDirty = false;
		m_nDelayedRebuildTick = 0;
		m_cachedVisGraph = BlockChunk::kVisGraphAllConnected;
		m_cachedOpaqueLayerMask = 0;
	}

	bool RenderableChunk::IsEmptyChunk()
	{
		return GetChunk() == NULL;
	}

	bool RenderableChunk::IsDirtyByNeighbor()
	{
		auto pChunk = GetChunk();
		return pChunk && pChunk->IsDirtyByNeighbor();
	}

	bool RenderableChunk::GetIsDirtyByBlockChange()
	{
		auto pChunk = GetChunk();
		return pChunk && pChunk->IsDirtyByBlockChange();
	}

	bool RenderableChunk::IsIntersect(CShapeSphere& sphere)
	{
		return !IsEmptyChunk() && m_pShapeAABB.Intersect(sphere);
	}

	void RenderableChunk::StaticInit()
	{

	}

	void RenderableChunk::StaticRelease()
	{
		BlockRenderTask::ReleaseTaskPool();
	}

	BlockChunk* RenderableChunk::GetChunk()
	{
		if (m_regionX >= 0 && m_pWorld)
		{
			BlockRegion * pOwnerBlockRegion = m_pWorld->GetRegion(m_regionX, m_regionZ);
			if (pOwnerBlockRegion)
				return pOwnerBlockRegion->GetChunk(m_packedChunkID, false);
		}
		return NULL;
	}

	bool RenderableChunk::IsNearbyChunksLoaded()
	{
		BlockChunk* pChunk = GetChunk();
		return pChunk && pChunk->IsNearbyChunksLoaded();
	}


	void RenderableChunk::ClearBuilderBuffer()
	{
		m_pendingMode = 0;
		m_pendingClean = false;
		m_pendingInterrupted = false;
		m_pendingSource = 0;
		m_pendingRevision = 0;
		m_pendingRays.reset();
		m_pendingDetailFaces = 0;
		for (auto& task : m_builder_tasks)
			BlockRenderTask::ReleaseTask(task);
		m_builder_tasks.clear();

		for (auto& buf : m_memoryBuffers)
		{
			buf.ReleaseBuffer();
		}
		m_memoryBuffers.clear();
	}

	void RenderableChunk::ClearRenderTasks()
	{
		m_totalFaceCount = 0;
		for (uint32_t i = 0; i < m_renderTasks.size(); i++)
			BlockRenderTask::ReleaseTask(m_renderTasks[i]);
		m_renderTasks.clear();
	}

	void RenderableChunk::ResetActiveDetail()
	{
		if (m_retained)
		{
			m_retained->activeRays.reset();
			m_retained->activeDetailFaces = 0;
		}
		m_activeMode = 0;
	}

	void RenderableChunk::ReleaseVertexBuffers()
	{
		ResetActiveDetail();
		ParaVertexBufferPool* pPool = GetVertexBufferPool();

		for (auto vertexBuffer : m_vertexBuffers)
		{
			pPool->ReleaseBuffer(vertexBuffer);
		}
		m_vertexBuffers.clear();
	}

	ParaVertexBufferPool* RenderableChunk::GetVertexBufferPool()
	{
		static std::string s_pool_name = "chunk";
		return CVertexBufferPoolManager::GetInstance().CreateGetPool(s_pool_name);
	}

	ParaVertexBuffer* RenderableChunk::RequestVertexBuffer(int32 nFreeFaceCountInVertexBuffer)
	{
		auto* pool = GetVertexBufferPool();
		const uint32 bytes = nFreeFaceCountInVertexBuffer * sizeof(BlockVertexCompressed) * 4;
		ParaVertexBuffer* pVertexBuffer = m_pendingMode ?
			pool->CreateCompactBuffer(bytes, 32 * 4 * sizeof(BlockVertexCompressed), block_vertex::FVF, D3DUSAGE_WRITEONLY) :
			pool->CreateBuffer(bytes, block_vertex::FVF, D3DUSAGE_WRITEONLY);
		if (pVertexBuffer && pVertexBuffer->IsValid())
		{
			m_vertexBuffers.push_back(pVertexBuffer);
			return pVertexBuffer;
		}
		else
		{
			OUTPUT_LOG("warn: failed to CreateVertexBuffer of size %d for renderable chunk\n", nFreeFaceCountInVertexBuffer);
			return NULL;
		}
	}

	void RenderableChunk::StaticReleaseInstGroup(std::vector<RenderableChunk::InstanceGroup* >* pInstances)
	{
		for (int i = 0; i < (int)pInstances->size(); i++)
		{
			SAFE_DELETE((*pInstances)[i]);
		}
		pInstances->clear();
		delete pInstances;
	}

	BlockGeneralTessellator& RenderableChunk::GetBlockTessellator()
	{
		thread_local static BlockGeneralTessellator tessellator(m_pWorld);
		tessellator.SetWorld(m_pWorld);
		return tessellator;
	}

	bool RenderableChunk::IsDirtyByBlockChange() const
	{
		return m_bIsDirtyByBlockChange;
	}

	void RenderableChunk::IsDirtyByBlockChange(bool val)
	{
		m_bIsDirtyByBlockChange = val;
	}

	std::vector<RenderableChunk::InstanceGroup* >& RenderableChunk::GetInstanceGroups()
	{
		thread_local static std::vector<InstanceGroup*> tls_instanceGroups;
		return tls_instanceGroups;
	}

	std::unordered_map<int64_t, int>& RenderableChunk::GetInstanceMap()
	{
		thread_local static std::unordered_map<int64_t, int> tls_instance_map;
		if (tls_instance_map.bucket_count() < 64)
			tls_instance_map.reserve(64);
		return tls_instance_map;
	}

	void RenderableChunk::ResetInstanceGroups()
	{
		std::vector<InstanceGroup* >& instanceGroups = GetInstanceGroups();
		int nInstanceSize = (int)instanceGroups.size();
		for (int i = 0; i < nInstanceSize; i++)
		{
			InstanceGroup* group = (instanceGroups[i]);
			if (!group->isEmpty())
				group->reset();
			else
				break;
		}
		if (nInstanceSize == 0)
			instanceGroups.push_back(new InstanceGroup());

		GetInstanceMap().clear();
	}

	int32 RenderableChunk::BuildInstanceGroupsByIdAndData(BlockChunk* pChunk)
	{
		int32 totalFaceCount = 0;
		int32 cachedGroupIdx = 0;
		uint16_t nSize = (uint16_t)pChunk->m_blockIndices.size();
		std::unordered_map<int64_t, int>& instance_map = GetInstanceMap();
		std::vector<InstanceGroup* >& instanceGroups = GetInstanceGroups();

		for (uint16_t i = 0; i < nSize; i++)
		{
			Block* pBlock = pChunk->GetBlock(i);
			if (!pBlock)
				continue;

			if (pBlock->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_cubeModel)
				&& pChunk->IsVisibleBlock(i, pBlock))
			{
				//find correct group,nearby blocks may use the same template,so we 
				//compare it with current group first.
				uint32 nBlockID = pBlock->GetTemplate()->GetID();
				uint32 nBlockData = pBlock->GetTemplate()->HasColorData() ? 0 : pBlock->GetUserData();
				BlockModel& blockmodel = pBlock->GetTemplate()->GetBlockModelByData(nBlockData);
				if (nBlockData > 0)
					nBlockID = ((nBlockData << 12) | nBlockID);
				auto curIndex = instance_map.find(nBlockID);
				if (curIndex != instance_map.end())
				{
					cachedGroupIdx = curIndex->second;
				}
				else // if(m_instanceGroups[cachedGroupIdx].m_pTemplate != pBlock->GetTemplate())
				{
					for (uint32_t j = 0; j < instanceGroups.size(); j++)
					{
						if (instanceGroups[j]->m_pTemplate == pBlock->GetTemplate() && instanceGroups[j]->m_blockData == nBlockData)
						{
							cachedGroupIdx = j;
							break;
						}
						else if (instanceGroups[j]->m_pTemplate == 0)
						{
							//template doesn't match any group 
							instanceGroups[j]->m_pTemplate = pBlock->GetTemplate();
							instanceGroups[j]->m_blockData = nBlockData;
							cachedGroupIdx = j;
							break;
						}
					}

					if (instanceGroups[cachedGroupIdx]->m_pTemplate != pBlock->GetTemplate() || instanceGroups[cachedGroupIdx]->m_blockData != nBlockData)
					{
						instanceGroups.push_back(new InstanceGroup());
						cachedGroupIdx = instanceGroups.size() - 1;
						instanceGroups[cachedGroupIdx]->m_pTemplate = pBlock->GetTemplate();
						instanceGroups[cachedGroupIdx]->m_blockData = nBlockData;
					}
					instance_map[nBlockID] = cachedGroupIdx;
				}

				uint32 nFaceCount = blockmodel.GetFaceCount();
				instanceGroups[cachedGroupIdx]->AddInstance(i, nFaceCount);
				totalFaceCount += nFaceCount;

				if (!pChunk->HasBlockMaterial(i)) continue;

				// 按照材质分类
				for (uint32_t j = 0; j < nFaceCount; j++)
				{
					int32_t materialId = pChunk->GetBlockFaceMaterial(i, j);
					if (materialId > 0)
					{
						int64_t materialInstanceKey = ((int64_t)materialId) << 32;
						auto curIndex = instance_map.find(materialInstanceKey);
						if (curIndex != instance_map.end())
						{
							cachedGroupIdx = curIndex->second;
						}
						else 
						{
							for (uint32_t j = 0; j < instanceGroups.size(); j++)
							{
								if (instanceGroups[j]->m_materialId == materialId || instanceGroups[j]->m_pTemplate == 0)
								{
									cachedGroupIdx = j;
									break;
								}
							}

							if (instanceGroups[cachedGroupIdx]->m_materialId != materialId)
							{
								if (instanceGroups[cachedGroupIdx]->m_pTemplate != 0)
								{
									cachedGroupIdx = instanceGroups.size();
									instanceGroups.push_back(new InstanceGroup());
								}
								instanceGroups[cachedGroupIdx]->m_pTemplate = pBlock->GetTemplate();
								instanceGroups[cachedGroupIdx]->m_blockData = nBlockData;
								instanceGroups[cachedGroupIdx]->m_materialId = materialId;
							}
							instance_map[materialInstanceKey] = cachedGroupIdx;
						}
						// 同一个方块不重复加
						if (instanceGroups[cachedGroupIdx]->instances.size() == 0 || instanceGroups[cachedGroupIdx]->instances.back() != i)
						{
							instanceGroups[cachedGroupIdx]->AddInstance(i, 1);
							totalFaceCount += 1;
						}
					}
				}
			}
		}
		return totalFaceCount;
	}

	RenderableChunk::ChunkBuildState RenderableChunk::GetChunkBuildState() const
	{
		return m_chunkBuildState;
	}

	void RenderableChunk::SetChunkBuildState(RenderableChunk::ChunkBuildState val)
	{
		if (val == ChunkBuild_Ready)
			SetDelayedRebuildTick(0);
		m_chunkBuildState = val;
	}

	void RenderableChunk::WaitUntilChunkReady()
	{
		while (IsBuildingBuffer())
		{
			SLEEP(1);
		}
	}


	void RenderableChunk::RebuildRenderBufferToMemory(Scoped_ReadLock<BlockReadWriteLock>* Lock_, int* pnCpuYieldCount)
	{
		if (GetChunkBuildState() != ChunkBuild_Rebuilding)
			return;
		BlockRegion* pOwnerBlockRegion = m_pWorld ? m_pWorld->GetRegion(m_regionX, m_regionZ) : nullptr;
		if (!pOwnerBlockRegion || pOwnerBlockRegion->IsLocked())
		{
			SetChunkDirty(true);
			return;
		}

		// After an edit interrupted a build, finish one section under the read
		// lock. Otherwise a writer every frame can interrupt every attempt.
		BuildReadScope reads(*this, pOwnerBlockRegion, m_retryMesh ? nullptr : Lock_, pnCpuYieldCount);

		// make chunk not dirty anymore, safe to call, since main thread has write lock that will 
		// not modify the block world when this function is being executed. 
		const int requested = m_detailMode.load();
		bool clean = requested >= 0 && !IsDirty() && !pOwnerBlockRegion->IsChunkDirty(m_packedChunkID);
		m_isDirty = false;

		if (IsMainRenderer())
			pOwnerBlockRegion->SetChunkDirty(m_packedChunkID, false);

		ClearBuilderBuffer();
		m_pendingClean = clean;
		m_pendingSource = pOwnerBlockRegion->DistantSource();

		BlockChunk* pChunk = pOwnerBlockRegion->GetChunk(m_packedChunkID, false);
		if (!pChunk)
		{
			m_cachedVisGraph = BlockChunk::kVisGraphAllConnected;
			m_cachedOpaqueLayerMask = 0;
			return;
		}
		m_pendingRevision = pChunk->MeshRevision();
		m_cachedVisGraph = pChunk->GetRenderVisibilityGraph();
		m_cachedOpaqueLayerMask = pChunk->GetOpaqueLayerMask();
		//------------------------------------------------------------------------
		//fill instance group
		m_pendingMode = uint16_t((std::max)(0, requested));
		ResetInstanceGroups();
		if (!reads.YieldToWriter(pChunk)) return;
		int32 totalFaceCount = BuildInstanceGroupsByIdAndData(pChunk);
		if (!reads.YieldToWriter(pChunk)) return;
		if (totalFaceCount <= 0)
			return;

		SortAndMergeInstanceGroupsByTexture();
		if (!reads.YieldToWriter(pChunk)) return;
		//----------------------------------------------------------
		//2.create a big buffer to hold all blocks

		uint32_t bufferSize = sizeof(BlockVertexCompressed) * (totalFaceCount * 4);

		BlockRenderMethod dwShaderID = (BlockRenderMethod)GetShaderID();

		const int detail = m_pendingMode;
		if (detail && dwShaderID == BLOCK_RENDER_FANCY_SHADER)
		{
			BuildRealWorld(pChunk, detail, &reads);
			return;
		}
		int32 nFaceCountCompleted = 0;

		const int32 maxFaceCountPerBatch = BlockConfig::g_maxFaceCountPerBatch;
		//-------------------------------------------------------------
		//3.fill buffer
		BlockGeneralTessellator& tessellator = GetBlockTessellator();
		int32 nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
		int32 nMemoryBufferIndex = 0;
		ParaVertexBuffer memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);

		BlockVertexCompressed* pVertices;
		memoryBuffer.Lock((void**)&pVertices);
		uint32_t vertexOffset = 0;
		std::vector<InstanceGroup* >& instanceGroups = GetInstanceGroups();
		int nSize = (int)instanceGroups.size();
		InstanceGroup* pInstGroup = NULL;
		InstanceGroup* pLastInstGroup = NULL;
		BlockRenderTask *pTask = NULL;
		for (int i = 0; (i < nSize && (pInstGroup = instanceGroups[i])->instances.size()>0); i++)
		{
			BlockTemplate* pTemplate = pInstGroup->m_pTemplate;
			uint32_t nBlockData = pInstGroup->m_blockData;
			std::vector<uint16_t>& instanceGroup = pInstGroup->instances;
			uint32 groupSize = instanceGroup.size();
			uint32 instCount = groupSize;
			int32_t materialId = pInstGroup->m_materialId;
			int nMaxFaceCountPerInstance = pTemplate->GetBlockModelByData(nBlockData).GetFaceCount();

			if (nFreeFaceCountInVertexBuffer < (int32)pInstGroup->GetFaceCount())
			{
				if (nFreeFaceCountInVertexBuffer < (maxFaceCountPerBatch*0.1))
				{
					m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
					memoryBuffer.Unlock();
					nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
					memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);
					memoryBuffer.Lock((void**)&pVertices);
					vertexOffset = 0;
					pLastInstGroup = NULL;
				}
				if (nFreeFaceCountInVertexBuffer < (int32)pInstGroup->GetFaceCount())
				{
					instCount = nFreeFaceCountInVertexBuffer / nMaxFaceCountPerInstance;
				}
				else
				{
					instCount = groupSize;
				}
			}

			//add render task
			if (!pTask || !(pInstGroup->CanShareRenderBufferWith(pLastInstGroup)))
			{
				pTask = BlockRenderTask::CreateTask();
				pTask->Init(pTemplate, nBlockData, vertexOffset, pChunk->m_minBlockId_ws, nMemoryBufferIndex);
				pTask->SetMaterialId(pInstGroup->m_materialId);
				m_builder_tasks.push_back(pTask);
				pLastInstGroup = pInstGroup;
			}

			int32 batchInstCount = 0;
			int32 unprocessedInstCount = groupSize;
			for (int inst = 0; inst < (int)groupSize; inst++)
			{
				//start a new one if instances can't fit into one batch
				batchInstCount++;
				if (nFreeFaceCountInVertexBuffer < nMaxFaceCountPerInstance)
				{
					m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
					memoryBuffer.Unlock();
					nFreeFaceCountInVertexBuffer = Math::Min(maxFaceCountPerBatch, totalFaceCount - nFaceCountCompleted);
					memoryBuffer = RequestMemoryBuffer(nFreeFaceCountInVertexBuffer, &nMemoryBufferIndex);
					memoryBuffer.Lock((void**)&pVertices);
					vertexOffset = 0;

					if (nFreeFaceCountInVertexBuffer < unprocessedInstCount*nMaxFaceCountPerInstance)
					{
						instCount = nFreeFaceCountInVertexBuffer / nMaxFaceCountPerInstance;
					}
					else
					{
						instCount = unprocessedInstCount;
					}
					pTask = BlockRenderTask::CreateTask();
					pTask->Init(pTemplate, nBlockData, vertexOffset, pChunk->m_minBlockId_ws, nMemoryBufferIndex);
					pTask->SetMaterialId(materialId);
					m_builder_tasks.push_back(pTask);
					pLastInstGroup = pInstGroup;

					batchInstCount = 1;
				}

				//--------------------------------------------------------------
				// assemble block model data
				//--------------------------------------------------------------
				BlockVertexCompressed* pBlockModelVertices = NULL;
				unprocessedInstCount--;
				int32 nFaceCount = tessellator.TessellateBlock(pChunk, instanceGroup[inst], dwShaderID, &pBlockModelVertices, materialId);
				if (nFaceCount > 0)
				{
					int32 nVertexCount = nFaceCount * 4;
					if (nFreeFaceCountInVertexBuffer >= nFaceCount)
					{
						memcpy(pVertices, pBlockModelVertices, sizeof(BlockVertexCompressed)*nVertexCount);
						pVertices += nVertexCount;
						vertexOffset += nVertexCount;

						nFaceCountCompleted += nFaceCount;
						pTask->AddRectFace(nFaceCount);
						nFreeFaceCountInVertexBuffer -= nFaceCount;
					}
					else
					{
						// this could happen when block changes when we are still processing it. 
						OUTPUT_LOG("fatal error: not enough face count in vertex buffer. \n");
					}
				}
				if (!reads.YieldToWriter(pChunk))
				{
					memoryBuffer.Unlock();
					return;
				}
			}
		}
		m_memoryBuffers[nMemoryBufferIndex].SetUsedSize(vertexOffset * sizeof(BlockVertexCompressed));
		memoryBuffer.Unlock();
	}

	ParaMemoryBuffer RenderableChunk::RequestMemoryBuffer(int32 nFaceCountInVertexBuffer, int32* pBufferIndex)
	{
		ParaMemoryBuffer memBuffer;
		if (memBuffer.CreateBuffer(nFaceCountInVertexBuffer * sizeof(BlockVertexCompressed) * 4))
		{
			if (pBufferIndex)
				*pBufferIndex = m_memoryBuffers.size();
			m_memoryBuffers.push_back(memBuffer);
		}
		else
		{
			OUTPUT_LOG("warn: failed to RequestMemoryBuffer of size %d for renderable chunk\n", nFaceCountInVertexBuffer);
		}
		return memBuffer;
	}

	void RenderableChunk::UploadFromMemoryToDeviceBuffer()
	{
		// A clear or unload invalidates the whole source. Ordinary edits are
		// local to a section, even when they share a distant terrain patch.
		if (m_pendingSource)
		{
			auto discard = [&] {
				m_retryMesh = false;
				SetChunkDirty(true);
				ClearBuilderBuffer();
			};
			auto* region = GetPendingRegion();
			if (!region) return discard();
			// A script batch can acquire the region after GetPendingRegion.
			// Never wait for it or hold the lock across a GPU upload.
			Scoped_ReadLock<BlockReadWriteLock> read(region->GetReadWriteLock(), std::try_to_lock, __func__);
			if (!read.locked() || region->IsLocked() || region->DistantSource() != m_pendingSource)
				return discard();
			auto* chunk = region->GetChunk(m_packedChunkID, false);
			if (!chunk && m_pendingRevision) return discard();
			if (chunk && (m_pendingInterrupted || chunk->MeshRevision() != m_pendingRevision))
			{
				// Keep the last mesh for a single edit. Under continuous edits
				// display a complete intermediate snapshot on the retry, leaving
				// the latest change dirty. Never display a partial build.
				if (!chunk->IsDirty()) chunk->SetDirty(true);
				if (!m_retryMesh || m_pendingInterrupted || !m_pendingRevision)
				{
					m_retryMesh = true;
					if (!HasRenderableMesh()) SetChunkDirty(true);
					ClearBuilderBuffer();
					return;
				}
				m_pendingClean = false;
			}
		}
		m_retryMesh = false;
		// A second toggle can arrive before the asynchronous build finishes.
		// Preserve the current mesh if it is already the requested clean one.
		if (m_pendingClean && m_activeMode != m_pendingMode && !DetailPending() && !IsDirty())
		{
			ClearBuilderBuffer();
			return;
		}
		m_retryUploadAfterMs = 0;
		PrepareMeshUpload();
		ReleaseVertexBuffers();
		ClearRenderTasks();
		m_activeMode = m_pendingMode;

		if (!m_memoryBuffers.empty())
		{
			std::vector<int32> bufferRemap(m_memoryBuffers.size(), -1);
			for (size_t idx = 0; idx < m_memoryBuffers.size(); ++idx)
			{
				ParaMemoryBuffer& memBuffer = m_memoryBuffers[idx];
				const uint32 usedBytes = memBuffer.GetUsedSize();
				if (usedBytes == 0)
					continue;
				const int32 usedFaces = (int32)(usedBytes / (sizeof(BlockVertexCompressed) * 4));
				if (usedFaces <= 0)
					continue;
				auto* trace = ChunkUploadTrace::Current();
				const auto before = trace ? ChunkUploadTrace::Clock::now() : ChunkUploadTrace::Stamp{};
				ParaVertexBuffer* pBuffer = RequestVertexBuffer(usedFaces);
				const auto allocated = trace ? ChunkUploadTrace::Clock::now() : ChunkUploadTrace::Stamp{};
				if (trace) trace->allocUs += ChunkUploadTrace::Us(before, allocated);
				if (pBuffer)
				{
					pBuffer->UploadMemoryBuffer(memBuffer.GetMemoryPointer(), (int32)usedBytes);
					if (trace)
					{
						++trace->buffers;
						trace->copyUs += ChunkUploadTrace::Us(allocated, ChunkUploadTrace::Clock::now());
					}
					bufferRemap[idx] = (int32)m_vertexBuffers.size() - 1;
				}
				else
				{
					// Do not publish a partial mesh or rebuild it every frame under pressure.
					ReleaseVertexBuffers();
					ClearBuilderBuffer();
					SetChunkDirty(true);
					m_retryUploadAfterMs = GetTimeMS() + 200;
					return;
				}
			}

			// Culling uses the active mesh until this upload, even while the worker
			// is building the first batch of replacement faces.
			m_renderTasks.reserve(m_builder_tasks.size());
			for (BlockRenderTask* pTask : m_builder_tasks)
			{
				const int32 bufIdx = pTask->GetBufferIndex();
				const int32 mappedIdx = (bufIdx >= 0 && bufIdx < (int32)bufferRemap.size()) ? bufferRemap[bufIdx] : -1;
				if (mappedIdx >= 0 && mappedIdx < (int32)m_vertexBuffers.size() && pTask->GetPrimitiveCount() > 0)
				{
					// transfer render task ownership from builder task to render task. 
					pTask->SetVertexBuffer(m_vertexBuffers[mappedIdx]->GetDevicePointer());
					m_renderTasks.push_back(pTask);
					m_totalFaceCount += pTask->GetPrimitiveCount() / 2;
				}
				else
				{
					BlockRenderTask::ReleaseTask(pTask);
				}
			}
			if (m_retained)
			{
				m_retained->activeRays.swap(m_pendingRays);
				m_retained->activeDetailFaces = m_pendingDetailFaces;
			}
			m_builder_tasks.clear();
			ClearBuilderBuffer();
		}
		else
		{
			ClearBuilderBuffer();
		}
	}

	bool RenderableChunk::IsBuildingBuffer() const
	{
		const auto state = GetChunkBuildState();
		return state == ChunkBuild_Rebuilding || state == ChunkBuild_RequestRebuild;
	}

	bool RenderableChunk::IsReadyOrEmpty() const
	{
		const auto state = GetChunkBuildState();
		return state == ChunkBuild_Ready || state == ChunkBuild_empty;
	}

	Int16x3 RenderableChunk::GetChunkPosWs()
	{
		Uint16x3 curChunk;
		UnpackChunkIndex(m_packedChunkID, curChunk.x, curChunk.y, curChunk.z);
		return Int16x3(((m_regionX << 5) + curChunk.x), curChunk.y, ((m_regionZ << 5) + curChunk.z));
	}

	int32 RenderableChunk::GetDelayedRebuildTick() const
	{
		return m_nDelayedRebuildTick;
	}

	void RenderableChunk::SetDelayedRebuildTick(int32 val)
	{
		m_nDelayedRebuildTick = val;
	}

	int16 RenderableChunk::GetChunkViewDistance() const
	{
		return m_nChunkViewDistance;
	}

	void RenderableChunk::SetChunkViewDistance(int16 val)
	{
		m_nChunkViewDistance = val;
	}

	int RenderableChunk::GetViewIndex() const
	{
		return m_nViewIndex;
	}

	void RenderableChunk::SetViewIndex(int val)
	{
		m_nViewIndex = val;
	}

	void RenderableChunk::SortAndMergeInstanceGroupsByTexture()
	{
		std::vector<InstanceGroup* >& instanceGroups = GetInstanceGroups();
		auto itEnd = std::find_if(instanceGroups.begin(), instanceGroups.end(), [](InstanceGroup * pInst) {
			return pInst->GetFaceCount() == 0;
		});
		// sort by id and then by texture and then by face count. 
		std::sort(instanceGroups.begin(), itEnd, [](InstanceGroup* l, InstanceGroup* r) {
			if (l->m_pTemplate != r->m_pTemplate)
			{
				int nOrder1 = l->m_pTemplate->GetRenderPriority();
				int nOrder2 = r->m_pTemplate->GetRenderPriority();
				if (nOrder1 != nOrder2)
					return nOrder1 < nOrder2;
				else
				{
					return l->m_pTemplate->GetID() < r->m_pTemplate->GetID();
				}
			}
			else
			{
				return l->m_blockData < r->m_blockData;
			}
		});

		/* not needed any more, since we are already merging it during render task rebuild.
		// merge groups with identical textures.
		int nSize = (int)m_instanceGroups.size() - 1;
		for (int i = 0; i < nSize && m_instanceGroups[i]->GetFaceCount()>0; i++)
		{
			InstanceGroup* curInstance = m_instanceGroups[i];
			InstanceGroup* nextInstance = m_instanceGroups[i + 1];
			if (nextInstance->GetFaceCount() > 0)
			{
				if (curInstance->m_pTemplate == nextInstance->m_pTemplate &&
					curInstance->m_pTemplate->GetBlockModelByData(curInstance->m_blockData).GetTextureIndex() == nextInstance->m_pTemplate->GetBlockModelByData(nextInstance->m_blockData).GetTextureIndex())
				{
					// now merge the two instance group.
					// use the block data with larger face count for buffer size estimation.
					curInstance->m_blockData = nextInstance->m_blockData;
					(*curInstance) += (*nextInstance);
					nextInstance->reset();
					for (int j = i + 1; j < nSize; j++)
					{
						m_instanceGroups[j] = m_instanceGroups[j + 1];
						m_instanceGroups[j + 1] = nextInstance;
					}
					i--;
				}
			}
		}
		*/
	}

	int RenderableChunk::GetTotalRenderableChunks()
	{
		return s_nTotalRenderableChunks;
	}

	std::vector<BlockRenderTask*> RenderableChunk::GetRenderTasks()
	{
		return m_renderTasks;
	}

	const CShapeBox& RenderableChunk::GetShapeAABB() const
	{
		return m_pShapeAABB;
	}

	int RenderableChunk::GetShaderID() const
	{
		// TECH_BLOCK reads sun and torch light from separate channels, even
		// for a level 0 override. Baked RGB would light the same face twice.
		const int method = m_dwShaderID < 0 ? m_pWorld->GetBlockRenderMethod() : m_dwShaderID;
		return method == BLOCK_RENDER_FIXED_FUNCTION ? BLOCK_RENDER_FAST_SHADER : method;
	}

	void RenderableChunk::SetShaderID(int val)
	{
		m_dwShaderID = val;
	}

	bool RenderableChunk::IsMainRenderer() const
	{
		return m_bIsMainRenderer;
	}

	void RenderableChunk::SetIsMainRenderer(bool val)
	{
		m_bIsMainRenderer = val;
	}

	void RenderableChunk::ClearChunkData()
	{
		m_retryUploadAfterMs = 0;
		m_retryMesh = false;
		DropCachedMesh();
		m_retained.reset();
		m_detailMode = -1;
		SetChunkDirty(true);
		m_nDelayedRebuildTick = 0;
		m_cachedVisGraph = BlockChunk::kVisGraphAllConnected;
		m_cachedOpaqueLayerMask = 0;

		if (!IsBuildingBuffer())
		{
			// clear all buffers
			ClearRenderTasks();
			ClearBuilderBuffer();
		}
		else
		{
			OUTPUT_LOG("warn: chunk is rebuilding when clearing it\n");
		}
		ReleaseVertexBuffers();
		m_chunkBuildState = ChunkBuild_empty;
	}

	void RenderableChunk::RefreshVisibilityCache(CBlockWorld* pWorld)
	{
		if (!pWorld || m_regionX < 0)
			return;
		BlockRegion* pRegion = pWorld->GetRegion(m_regionX, m_regionZ);
		if (!pRegion || pRegion->IsLocked())
			return;
		BlockChunk* pChunk = pRegion->GetChunk(m_packedChunkID, false);
		if (!pChunk)
		{
			m_cachedVisGraph = BlockChunk::kVisGraphAllConnected;
			m_cachedOpaqueLayerMask = 0;
		}
		else
		{
			m_cachedVisGraph = pChunk->GetRenderVisibilityGraph();
			m_cachedOpaqueLayerMask = pChunk->GetOpaqueLayerMask();
		}
	}

	bool RenderableChunk::GetOpaqueOccluderBoxWS(Vector3& outMin, Vector3& outMax) const
	{
		int minLayer = 0;
		int maxLayer = 0;
		if (!BlockChunk::GetBestOpaqueLayerSpan(m_cachedOpaqueLayerMask, minLayer, maxLayer))
			return false;
		const Vector3& chunkMin = m_pShapeAABB.GetMin();
		const Vector3& chunkMax = m_pShapeAABB.GetMax();
		const float blockSize = BlockCoordinates::Scene().BlockSize();
		outMin.x = chunkMin.x;
		outMin.z = chunkMin.z;
		outMin.y = chunkMin.y + static_cast<float>(minLayer) * blockSize;
		outMax.x = chunkMax.x;
		outMax.z = chunkMax.z;
		outMax.y = chunkMin.y + static_cast<float>(maxLayer + 1) * blockSize;
		return true;
	}

	int RenderableChunk::GetRenderFrameCount() const
	{
		return m_nRenderFrameCount;
	}

	void RenderableChunk::SetRenderFrameCount(int val)
	{
		m_nRenderFrameCount = val;
	}

	int RenderableChunk::GetVertexBufferBytes()
	{
		int nTotalBytes = 0;
		for (auto vertexBuffer : m_vertexBuffers)
		{
			nTotalBytes += (int)vertexBuffer->GetBufferSize();
		}
		return nTotalBytes;
	}

	int RenderableChunk::GetLastBufferBytes()
	{
		int nTotalBytes = GetVertexBufferBytes();
		if (nTotalBytes > 0)
		{
			m_nLastVertexBufferBytes = nTotalBytes;
		}
		return m_nLastVertexBufferBytes;
	}

	bool RenderableChunk::InstanceGroup::CanShareRenderBufferWith(InstanceGroup* pOther /*= NULL*/)
	{
		if (pOther == NULL)
			return false;
		else
		{
			if (m_pTemplate->GetRenderPass() != pOther->m_pTemplate->GetRenderPass())
				return false;
			else if (m_materialId != pOther->m_materialId)
			{
				return false;
			}		
			else
			{
				// TODO: further test textures and categories, etc. 
				return (m_pTemplate->GetTexture0(m_blockData) == pOther->m_pTemplate->GetTexture0(pOther->m_blockData))
					&& (m_pTemplate->GetNormalMap() == pOther->m_pTemplate->GetNormalMap());
			}
		}
	}


}
