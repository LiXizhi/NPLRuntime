//-----------------------------------------------------------------------------
// Class:Block max model parser	
// Authors:	leio, LiXizhi, wujiajun(winless)
// Emails:	lixizhi@yeah.net
// Date:	2015.6.29
// Desc: at most 65535*65535*65535 blocks can be loaded
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "ParaXSerializer.h"
#include "BlockEngine/BlockModel.h"
#include "BlockEngine/BlockCommon.h"
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockTemplate.h"
#include "BlockEngine/BlockWorldClient.h"
#include "ParaXModel/ParaXModel.h"
#include "ParaXModel/ParaXBone.h"
#include "StringHelper.h"
#include "NPLHelper.h"
#include "NPLTable.h"
#include "ParaXModel/AnimTable.h"
#include "ParaXModel/XFileHelper.h"
#include "BMaxBlockModelNode.h"
#include <tinyxml.h>
#include <unordered_set>
#include <algorithm>
#include "BlockEngine/BlockDirection.h"
#include "BMaxAnimGenerator.h"
#include "BMaxParser.h"
#include "VoxelSurfaceCage.h"
#include "AnimalSurface.h"
#include "RealWorldLoft.h"

#include "ZipArchive.h"
#include "UrlLoaders.h"
#include "AsyncLoader.h"
#include "VoxelMesh/MarchingCubesTriangles.h"

/** @def define this to use algorithm that is not recursive for merging coplanar faces. */
#define USE_COPLANER_ALGORITHM_NON_RECURSIVE

namespace ParaEngine
{
	const int BMaxParser::MaxBoneLengthHorizontal = 50;
	const int BMaxParser::MaxBoneLengthVertical = 100;

	BMaxParser::BMaxParser(const char* filename, BMaxParser* pParent)
		: m_bAutoScale(true)
		, m_nHelperBlockId(90)
		, m_pAnimGenerator(NULL)
		, m_pParent(pParent)
		, m_bHasAnimation(false)
		, m_centerPos(0, 0, 0)
		, m_fScale(1.f)
		, m_nLodLevel(0)
		, m_bMergeCoplanerBlockFace(true)
	{
		m_bHasBoneBlock = false;
		if (filename)
			SetFilename(filename);
		//Load(pBuffer, nSize);
	}

	BMaxParser::~BMaxParser(void)
	{
		for (uint32 i = 0; i < m_blockModels.size(); i++)
		{
			SAFE_DELETE(m_blockModels[i]);
		}
		m_blockModels.clear();
		m_nodes.clear();
		SAFE_DELETE(m_pAnimGenerator);
	}

	static void ParseBMaxDocument(BMaxXMLDocument& doc, const char* pBuffer, int32 nSize)
	{
		std::string uncompressedData;

		if (IsZipData(pBuffer, nSize))
		{
			if (GetFirstFileData(pBuffer, nSize, uncompressedData))
			{
				pBuffer = uncompressedData.c_str();
			}
		}


		doc.Parse(pBuffer);
	}

	static BMaxRenderMode DeclaredRenderMode(BMaxXMLElement* root)
	{
		const char* mode = root ? root->Attribute("render_mode") : nullptr;
		return mode && strcmp(mode, "marching_cubes") == 0 ? BMaxRenderMode::MarchingCubes : BMaxRenderMode::Standard;
	}

	BMaxRenderMode ReadBMaxFileRenderMode(const std::string& filename)
	{
		BMaxXMLDocument doc;
		if (filename.compare(0, 7, "http://") == 0 || filename.compare(0, 8, "https://") == 0 ||
			filename.compare(0, 6, "ftp://") == 0)
		{
			CUrlLoader loader;
			CUrlProcessor processor;
			loader.SetUrl(filename.c_str());
			processor.SetUrl(filename.c_str());
			if (CAsyncLoader::GetSingleton().RunWorkItem(&loader, &processor, nullptr, nullptr) != S_OK ||
				processor.m_responseCode >= 400 || processor.GetData().empty())
				return BMaxRenderMode::FileDefault;
			auto& bytes = processor.GetData();
			bytes.push_back(0);
			ParseBMaxDocument(doc, bytes.data(), (int32)bytes.size() - 1);
		}
		else
		{
			CParaFile file;
			if (!file.OpenAssetFile(filename.c_str()) || file.isEof())
				return BMaxRenderMode::FileDefault;
			ParseBMaxDocument(doc, file.getBuffer(), file.getSize());
		}
		return DeclaredRenderMode(doc.FirstChildElement("pe:blocktemplate"));
	}

	void BMaxParser::Load(const char* pBuffer, int32 nSize)
	{
		m_nLodLevel = 0;
		BMaxXMLDocument doc;
		ParseBMaxDocument(doc, pBuffer, nSize);
		ParseHead(doc);
		ParseBlocks(doc);
	}

	void BMaxParser::ParseBlocks(BMaxXMLDocument& doc)
	{
		BMaxXMLElement* element = doc.FirstChildElement("pe:blocktemplate");
		if (element != NULL)
		{
			BMaxXMLElement* blocks_element = element->FirstChildElement("pe:blocks");
			if (blocks_element != NULL)
			{

				const char* value = blocks_element->GetText();
				if (m_realWorldStyle < 0 || !value) return;
				ParseBlocks_Internal(value);
				if (m_realWorldStyle && (m_nodes.empty() || m_nodes.size() > 65536 || m_bones.size() > 256))
					return;
				ParseBlockFrames();
				CalculateBoneWeights();
				if (m_realWorldStyle || UsesMarchingCubes()) {
					ParseVisibleBlocks();
				}
				else if (m_bMergeCoplanerBlockFace) {
					MergeCoplanerBlockFace();
				}
				else {
					CreatRectanglesFromBlocks();
				}
			}
		}
	}

	void BMaxParser::ParseBlocks_Internal(const char* value)
	{
		auto pBlockWorld = BlockWorldClient::GetInstance();
		vector<BMaxNodePtr> nodes;
		CShapeBox aabb;
		NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(value);
		for (NPL::NPLTable::IndexIterator_Type itCur = msg.index_begin(); itCur != msg.index_end(); ++itCur)
		{
			NPL::NPLObjectProxy& block = itCur->second;
			int x = (int)((double)block[1]);
			int y = (int)((double)block[2]);
			int z = (int)((double)block[3]);
			int template_id = (int)((double)block[4]);
			int block_data = (int)((double)block[5]);

			aabb.Extend(Vector3((float)x, (float)y, (float)z));
			auto pBlockTemplate = pBlockWorld ? pBlockWorld->GetBlockTemplate(template_id) : nullptr;

			if ((pBlockTemplate || template_id > 0) && m_nHelperBlockId != template_id)
			{
				if (template_id == BlockModelBlockId)
				{
					// A child asset can have its own transforms and materials.
					// Leave composite models entirely on their original path.
					if (m_realWorldStyle) { m_realWorldStyle = -1; return; }
					if (block[6].GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
					{
						NPL::NPLObjectProxy& entityData = block[6];
						NPL::NPLObjectProxy& attr = entityData["attr"];
						if (attr.GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
						{
							std::string sFilename = attr["filename"];
							if (!sFilename.empty())
							{
								if (IsFileNameRecursiveLoaded(sFilename))
								{
									OUTPUT_LOG("warning: bmax models reference the file %s recursively\n", sFilename.c_str());
								}
								else
								{
									BMaxBlockModelNodePtr node(new BMaxBlockModelNode(this, x, y, z, template_id, block_data));
									node->SetFilename(sFilename);
									Matrix4 matLocalTrans;
									matLocalTrans.identity();
									bool bHasTransform = false;

									float fScaling = (float)((double)attr["scale"]);
									if (fScaling != 0.f && fScaling != 1.f)
									{
										bHasTransform = true;
										matLocalTrans.makeScale(fScaling, fScaling, fScaling);
									}

									float fFacing = (float)((double)attr["facing"]);
									if (fFacing != 0.f)
									{
										bHasTransform = true;
										if (fScaling != 0.f && fScaling != 1.f)
										{
											Matrix4 rot;
											rot.makeRot(Quaternion(Vector3::UNIT_Y, fFacing), Vector3::ZERO);
											matLocalTrans = matLocalTrans * rot;
										}
										else
										{
											matLocalTrans.makeRot(Quaternion(Vector3::UNIT_Y, fFacing), Vector3::ZERO);
										}
									}

									float fOffsetX = (float)((double)attr["offsetX"]);
									float fOffsetY = (float)((double)attr["offsetY"]);
									float fOffsetZ = (float)((double)attr["offsetZ"]);
									if (fOffsetX != 0.f || fOffsetY != 0.f || fOffsetZ != 0.f)
									{
										const float fScaleCorrection = 1.f / m_sourceBlockSize;
										fOffsetX *= fScaleCorrection;
										fOffsetY *= fScaleCorrection;
										fOffsetZ *= fScaleCorrection;
										bHasTransform = true;
										matLocalTrans.offsetTrans(Vector3(fOffsetX, fOffsetY, fOffsetZ));
									}

									if (bHasTransform)
										node->SetTransform(matLocalTrans);

									nodes.push_back(BMaxNodePtr(node.get()));
								}
							}
						}
					}
				}
				else if (template_id == BoneBlockId)
				{

					m_bHasBoneBlock = true;
					int nBoneIndex = (int)m_bones.size();
					BMaxFrameNodePtr pFrameNode(new BMaxFrameNode(this, x, y, z, template_id, block_data, nBoneIndex));
					m_bones.push_back(pFrameNode);
					nodes.push_back(BMaxNodePtr(pFrameNode.get()));

					if (block[6].GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
					{
						NPL::NPLObjectProxy& entityData = block[6];

						std::string sBoneName = "";
						GetAnimGenerator()->ParseParameters(entityData, nBoneIndex, sBoneName);

						if (entityData[1].GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
						{
							NPL::NPLObjectProxy& cmd = entityData[1];
							if (cmd[1].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
							{
								if (!sBoneName.empty())
								{
									int nCount = GetNameAppearanceCount(sBoneName, true);
									if (nCount > 0) {
										std::ostringstream stream;
										stream << sBoneName << nCount;
										pFrameNode->GetBone()->SetName(stream.str());
									}
									else
										pFrameNode->GetBone()->SetName(sBoneName);

									pFrameNode->GetBone()->AutoSetBoneInfoFromName();
								}

								/*const std::string& sBoneName = cmd[1];
								if (!sBoneName.empty())
								{
								int nCount = GetNameAppearanceCount(sBoneName, true);
								if (nCount > 0){
								std::ostringstream stream;
								stream << sBoneName << nCount;
								pFrameNode->GetBone()->SetName(stream.str());
								}
								else
								pFrameNode->GetBone()->SetName(sBoneName);
								}*/

							}
						}
					}
				}
				else
				{
					const bool solid = !pBlockTemplate || pBlockTemplate->isSolidBlock();
					const bool obstruction = pBlockTemplate && pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_obstruction);
					const bool glass = pBlockTemplate
						? obstruction && pBlockTemplate->IsAlphaBlendedTexture() && pBlockTemplate->IsTransparentModel()
						: template_id == ModelRenderPass::BMaxGlassCategory || template_id == 95;
					const bool shaped = obstruction && pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_cubeModel);
					if (m_realWorldStyle && RealWorld::Surface::FiberMark::carpetSide(template_id,block_data)>=0)
					{
						// Retain the dye and plate orientation on the worker. The
						// carpet occupies air and must not change the solid mask.
						BMaxNodePtr node(new BMaxBlockModelNode(this,x,y,z,template_id,block_data));
						nodes.push_back(node);
					}
					else if (template_id == TransparentBlockId || (!solid && !shaped && !glass))
					{
						// Invisible connectors still transmit bone weights.
						BMaxNodePtr node(new BMaxBlockModelNode(this, x, y, z, TransparentBlockId, block_data));
						node->setSolid(false);
						nodes.push_back(node);
					}
					else
					{
						BMaxNodePtr node(new BMaxNode(this, x, y, z, template_id, block_data));
						node->setSolid(solid || (glass && shaped && !pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_customModel)));
						if (glass)
							node->materialCategory = ModelRenderPass::BMaxGlassCategory;
						else if (template_id == MetalBlockId || (template_id >= 286 && template_id <= 288) ||
							(pBlockTemplate && pBlockTemplate->GetCategoryID() == MetalBlockId))
							node->materialCategory = ModelRenderPass::BMaxMetalCategory;
						nodes.push_back(node);
					}
				}
			}
		}

		CalculateAABB(nodes);
		// set AABB and center
		/*m_blockAABB = aabb;
		m_centerPos = m_blockAABB.GetCenter();
		m_centerPos.y = 0;
		m_centerPos.x = (m_blockAABB.GetWidth() + 1.f) * 0.5f;
		m_centerPos.z = (m_blockAABB.GetDepth() + 1.f) * 0.5f;

		int offset_x = (int)m_blockAABB.GetMin().x;
		int offset_y = (int)m_blockAABB.GetMin().y;
		int offset_z = (int)m_blockAABB.GetMin().z;

		for (auto node : nodes)
		{
		node->x -= offset_x;
		node->y -= offset_y;
		node->z -= offset_z;
		InsertNode(node);
		}*/

		// set scaling;

	}

	void BMaxParser::ParseVisibleBlocks()
	{
		for (uint32 i = 0; i < m_blockModels.size(); i++)
		{
			SAFE_DELETE(m_blockModels[i]);
		}
		m_blockModels.clear();
		for (auto& item : m_nodes)
		{
			BMaxNode* node = item.second.get();
			if (node != NULL)
			{
				if (node->template_id == TransparentBlockId || ((m_realWorldStyle || UsesMarchingCubes()) && node->isSolid()) ||
					(m_realWorldStyle && RealWorld::Surface::FiberMark::carpetSide(node->template_id,node->block_data)>=0))
				{
					// Connectors are invisible. Surface builders read solid nodes directly.
				}
				else
				{
					BlockModel* tessellatedModel = new BlockModel();
					if (node->TessellateBlock(tessellatedModel) > 0)
					{
						node->SetBlockModel(tessellatedModel);
						m_blockModels.push_back(tessellatedModel);
					}
					else
					{
						node->SetBlockModel(NULL);
						delete tessellatedModel;
					}
				}
			}
		}
	}
	void BMaxParser::ScaleModels()
	{
		if (m_blockModels.size() == 0)
			return;
		float scale = m_fScale;

		int nSize = (int)m_blockModels.size();
		for (int i = 0; i < nSize; i++)
		{
			BlockModel* model = m_blockModels.at(i);
			int nVertices = model->GetVerticesCount();
			BlockVertexCompressed* pVertices = model->GetVertices();
			for (int k = 0; k < nVertices; k++)
			{
				pVertices[k].position[0] *= scale;
				pVertices[k].position[1] *= scale;
				pVertices[k].position[2] *= scale;
			}
		}
	}

	float BMaxParser::CalculateScale(float length)
	{
		int nPowerOf2Length = Math::NextPowerOf2((int)(length + 0.1f));
		return m_sourceBlockSize / nPowerOf2Length;
	}

	int64 BMaxParser::GetIndexFromXmlElement(BMaxXMLElement* node, const char* name, int& x, int& y, int& z)
	{
		if (node == NULL)
		{
			return -1;
		}
		const char* id = node->Attribute(name);
		std::string id_str;
		if (id)
		{
			id_str = id;
			std::vector<std::string> ids;
			StringHelper::split(id_str, ",", ids);
			if (ids.size() > 2)
			{
				x = atoi(ids[0].c_str());
				y = atoi(ids[1].c_str());
				z = atoi(ids[2].c_str());
				x -= (int)m_blockAABB.GetMin().x;
				y -= (int)m_blockAABB.GetMin().y;
				z -= (int)m_blockAABB.GetMin().z;

				int64 index = (int64)GetNodeIndex(x, y, z);
				return index;
			}
		}
		return -1;
	}

	BMaxNode* BMaxParser::GetBMaxNode(int x, int y, int z)
	{
		if (x >= 0 && y >= 0 && z >= 0) // && x < 256 && y < 256 && z < 256
			return GetNode((uint16)x, (uint16)y, (uint16)z);
		else
			return NULL;
	}

	int64 BMaxParser::InsertNode(BMaxNodePtr& nodePtr)
	{
		auto index = nodePtr->GetIndex();
		if (GetNode(nodePtr->x, nodePtr->y, nodePtr->z) == NULL)
		{
			m_nodes[index] = nodePtr;
		}
		return index;
	}
	void BMaxParser::ParseHead(BMaxXMLDocument& doc)
	{
		BMaxXMLElement* element = doc.FirstChildElement("pe:blocktemplate");
		if (element != NULL)
		{
			int32_t coordinateVersion = 0;
			if (ReadValue(element, "block_coordinate_version", coordinateVersion) && coordinateVersion == 1)
				m_cellCenter = 0.5f;
			float sourceSize = 0;
			if (ReadValue(element, "block_size", sourceSize) && sourceSize > 0 && std::isfinite(1.f / sourceSize) && std::isfinite(sourceSize))
				m_sourceBlockSize = sourceSize;
			if (m_renderMode == BMaxRenderMode::FileDefault)
				m_renderMode = DeclaredRenderMode(element);
			if (m_realWorldStyle)
			{
				std::string hint;
				ReadValue(element, "realworld", hint);
				if (hint == "off") m_realWorldStyle = -1;
				else if (m_realWorldStyle == RealWorld::Surface::Auto)
				{
					if (hint == "organic") m_realWorldStyle = RealWorld::Surface::Organic;
					else if (hint == "hard") m_realWorldStyle = RealWorld::Surface::Hard;
					else if (hint == "field" || hint == "animal" || hint == "skeleton" || hint == "parts")
					{
						m_realWorldStyle = RealWorld::Surface::Organic;
						m_animalSurface = hint == "field" ? AnimalField : hint == "skeleton" ? AnimalSkeleton :
							hint == "parts" ? AnimalParts : AnimalAdaptive;
					}
					std::string finish;
					ReadValue(element, "realworld_finish", finish);
					if (finish == "coat") m_realWorldFinish = ModelRenderPass::BMaxDrawingCoat;
					else if (finish == "scales") m_realWorldFinish = ModelRenderPass::BMaxDrawingScales;
					else if (finish == "paint") m_realWorldFinish = ModelRenderPass::BMaxPaintCategory;
				}
			}
			std::string auto_scale;
			ReadValue(element, "auto_scale", auto_scale);
			if (auto_scale == "false" || auto_scale == "False")
			{
				m_bAutoScale = false;
			}
			std::string physProp;
			if (ReadValue(element, "physics_property", physProp) && !physProp.empty())
			{
				m_sDefaultPhysicsProperty = physProp;
			}
			BMaxXMLElement* physElem = element->FirstChildElement("pe:physics");
			if (physElem != NULL)
			{
				const char* text = physElem->GetText();
				if (text && text[0])
				{
					m_sDefaultPhysicsProperty = text;
				}
			}
		}
	}

	CParaXModel* BMaxParser::ParseRealWorld(const char* data, int32 size, int style, const RealWorld::Appearance* plan)
	{
		if (!data || size <= 0 || size > 3*1024*1024 || style < 1 || style > 3) return nullptr;
		m_realWorldStyle = style;
		m_appearance = plan;
		m_renderMode = BMaxRenderMode::Standard;
		Load(data, size);
		if (m_realWorldStyle <= 0 || m_nodes.empty() || m_nodes.size() > 65536 || m_bones.size() > 256)
			return nullptr;
		FillVerticesAndIndices();
		if (m_vertices.empty()) return nullptr;
		ParaXHeaderDef header;
		auto* mesh = new CParaXModel(header);
		FillParaXModelData(mesh, 0);
		mesh->SetBmaxModel();
		return mesh;
	}

	CParaXModel* BMaxParser::ParseRealWorldRig(const std::vector<ModelVertex>& rest, int bones, int style, const RealWorld::Appearance* plan)
	{
		if (bones <= 0 || bones > 256 || rest.size() < 24 || rest.size()%4 || style < 1 || style > 3)
			return nullptr;
		for (const auto& v : rest)
			if (v.bones[0] >= bones) return nullptr;
		m_realWorldStyle = style == RealWorld::Surface::Auto ? RealWorld::Surface::Organic : style;
		m_appearance = plan;
		m_realWorldRest = &rest;
		FillVerticesAndIndices();
		m_realWorldRest = nullptr;
		return CreateRealWorldMesh(bones);
	}

	CParaXModel* BMaxParser::ParseRealWorldProfile(const std::string& profile, int bones, bool& additive)
	{
		RealWorld::Surface::Loft loft;
		if (!loft.build(profile,bones)) return nullptr;
		additive = loft.additive;
		CShapeAABB box;
		m_vertices.reserve(loft.vertices.size());
		for (const auto& v : loft.vertices)
		{
			ModelVertex mv{};
			mv.pos = Vector3(v.p.x,v.p.y,v.p.z);
			mv.normal = Vector3(v.n.x,v.n.y,v.n.z);
			mv.color0 = v.color;
			for (int k = 0; k < 2; ++k)
			{
				mv.bones[k] = v.bones[k];
				mv.weights[k] = v.weights[k];
			}
			m_vertices.push_back(mv);
			box.Extend(mv.pos);
		}
		box.GetMin(m_minExtent);
		box.GetMax(m_maxExtent);
		auto* geo = AddGeoset();
		for (int mat = 0; mat < 3; ++mat)
		{
			const auto& part = loft.indices[mat];
			if (part.empty()) continue;
			auto* pass = AddRenderPass();
			pass->geoset = geo->id;
			pass->SetStartIndex((int)m_indices.size());
			pass->SetCategoryId(mat == 1 ? ModelRenderPass::BMaxPaintCategory : mat == 2 ? ModelRenderPass::BMaxGlassCategory :
				loft.coated ? ModelRenderPass::BMaxCoatCategory : loft.scales ? ModelRenderPass::BMaxScaleCategory : 0);
			pass->indexCount = (uint16)part.size();
			if (mat == 2)
			{
				pass->blendmode = BM_ALPHA_BLEND;
				pass->nozwrite = true;
				pass->force_local_tranparency = true;
			}
			m_indices.insert(m_indices.end(),part.begin(),part.end());
		}
		geo->icount = (uint16)m_indices.size();
		return CreateRealWorldMesh(bones);
	}

	CParaXModel* BMaxParser::CreateRealWorldMesh(int bones)
	{
		if (m_vertices.empty()) return nullptr;
		ParaXHeaderDef header;
		auto* mesh = new CParaXModel(header);
		FillParaXModelData(mesh, 0);
		mesh->SetBmaxModel();
		// Only transforms are used. The source rig owns all animation data.
		mesh->m_objNum.nBones = bones;
		if (bones)
		{
			mesh->bones = new Bone[bones];
			mesh->animated = mesh->animBones = true;
		}
		return mesh;
	}

	CParaXModel* BMaxParser::ParseParaXModel()
	{
		ClearModel();
		CParaXModel* pMesh = NULL;
		ParaXHeaderDef m_xheader;
		pMesh = new CParaXModel(m_xheader);
		FillVerticesAndIndices();
		FillParaXModelData(pMesh);
		pMesh->SetBmaxModel();
		return pMesh;
	}

	CParaXModel * BMaxParser::ParseParaXModel(uint32 nMaxTriangleCount)
	{
		if (UsesMarchingCubes())
		{
			if (m_indices.empty() && m_nLodLevel == 0)
				FillVerticesAndIndices();
			while (m_indices.size() / 3 > nMaxTriangleCount)
			{
				PerformLod();
				ClearModel();
				FillVerticesAndIndices(nMaxTriangleCount);
			}
		}
		else
		{
			ClearModel();
			CalculateLod(nMaxTriangleCount);
			FillVerticesAndIndices(nMaxTriangleCount);
		}

		CParaXModel* pMesh = NULL;
		ParaXHeaderDef m_xheader;
		pMesh = new CParaXModel(m_xheader);
		pMesh->SetBmaxModel();
		FillParaXModelData(pMesh, nMaxTriangleCount);
		return pMesh;
	}

	const std::string& BMaxParser::GetFilename() const
	{
		return m_filename;
	}

	void BMaxParser::SetFilename(const std::string& val)
	{
		m_filename = val;
	}

	void BMaxParser::SetAutoScale(bool value)
	{
		m_bAutoScale = value;
	}

	bool BMaxParser::IsAutoScale()
	{
		return m_bAutoScale;
	}

	const Vector3& BMaxParser::GetCenterPos() const
	{
		return m_centerPos;
	}



	void BMaxParser::MergeCoplanerBlockFace()
	{
		ParseVisibleBlocks();

		m_rectangles.clear();
		for (auto& item : m_nodes)
		{
			BMaxNode *node = item.second.get();
			if (node->GetBlockModel() && node->isSolid() && !(node->GetBlockModel()->IsUniformLighting()))
			{
				for (int i = 0; i < 6; i++)
				{
					if (node->IsFaceNotUse(i))
					{
						FindCoplanerFace(node, i);
					}
				}
			}
		}

		float fScale = m_fScale;
		if (m_nLodLevel > 0) {
			fScale *= (float)pow(2, m_nLodLevel);
		}

		for (RectanglePtr& rectangle : m_rectangles)
		{
			rectangle->ScaleVertices(fScale);
		}
		// OUTPUT_LOG("rect count %d \n", m_rectangles.size());
	}

	void BMaxParser::CreatRectanglesFromBlocks()
	{
		ParseVisibleBlocks();

		m_rectangles.clear();
		for (auto& item : m_nodes)
		{
			BMaxNode *node = item.second.get();
			if (node->GetBlockModel() && node->isSolid() && !node->GetBlockModel()->IsUniformLighting())
			{
				for (int i = 0; i < 6; i++)
				{
					if (!node->IsFaceNotUse(i))
						continue;
					RectanglePtr rectangle(new Rectangle(node, i));
					rectangle->CloneNodes();
					m_rectangles.push_back(rectangle);
				}
			}
		}

		float fScale = m_fScale;
		if (m_nLodLevel > 0) {
			fScale *= (float)pow(2, m_nLodLevel);
		}

		for (RectanglePtr& rectangle : m_rectangles)
		{
			rectangle->ScaleVertices(fScale);
		}
	}


	bool BMaxParser::IsCoplaneNode(BMaxNode* node1, BMaxNode* node2, int nFaceIndex)
	{
		return (node1 && node2 && node1->isSolid() && node2->isSolid() &&
			node2->IsFaceNotUse(nFaceIndex) &&
			node1->materialCategory == node2->materialCategory &&
			node1->GetColor() == node2->GetColor() &&
			node1->GetBoneIndex() == node2->GetBoneIndex() &&
			node2->GetBlockModel() && node2->GetBlockModel()->GetVerticesCount() > 0);
	}

	void BMaxParser::FindCoplanerFace(BMaxNode* node, uint32 nFaceIndex)
	{
#ifdef USE_COPLANER_ALGORITHM_NON_RECURSIVE
		const Vector3 *directionOffsetTable = Rectangle::DirectionOffsetTable;
		int nIndex = nFaceIndex * 4;
		BMaxNode* coplanar_node = node;

		const Vector3& offset = directionOffsetTable[nIndex];
		int nLength = 0;
		for (nLength = 0; IsCoplaneNode(node, node->GetNeighbourByOffset(offset*(nLength + 1.f)), nFaceIndex); ++nLength)
		{
		}
		int nLength2 = 0;
		for (nLength2 = 0; IsCoplaneNode(node, node->GetNeighbourByOffset(-offset * (nLength2 + 1.f)), nFaceIndex); ++nLength2)
		{
		}

		const Vector3& offset2 = directionOffsetTable[nIndex + 1];
		int nLength1 = 0;
		bool bBreak = false;
		for (nLength1 = 0; !bBreak; ++nLength1)
		{
			for (int i = -nLength2; i <= nLength; i++)
			{
				if (!IsCoplaneNode(node, node->GetNeighbourByOffset(offset2*(nLength1 + 1.f) + offset * (float)i), nFaceIndex))
				{
					nLength1 = nLength1 - 1;
					bBreak = true;
					break;
				}
			}
		}
		int nLength3 = 0;
		bBreak = false;
		for (nLength3 = 0; !bBreak; ++nLength3)
		{
			for (int i = -nLength2; i <= nLength; i++)
			{
				if (!IsCoplaneNode(node, node->GetNeighbourByOffset(-offset2 * (nLength3 + 1.f) + offset * (float)i), nFaceIndex))
				{
					nLength3 = nLength3 - 1;
					bBreak = true;
					break;
				}
			}
		}
		// mark all faces as used
		node->SetFaceUsed(nFaceIndex);
		for (int i = -nLength2; i <= nLength; i++)
		{
			for (int j = -nLength3; j <= nLength1; j++)
			{
				auto node_ = node->GetNeighbourByOffset(offset * (float)i + offset2 * (float)j);
				if (node_)
					node_->SetFaceUsed(nFaceIndex);
			}
		}

		RectanglePtr rectangle(new Rectangle(node, nFaceIndex));
		m_rectangles.push_back(rectangle);
		rectangle->SetCornerNode(node->GetNeighbourByOffset(offset * (float)nLength - offset2 * (float)nLength3), 1);
		rectangle->SetCornerNode(node->GetNeighbourByOffset(offset2 * (float)nLength1 + offset * (float)nLength), 2);
		rectangle->SetCornerNode(node->GetNeighbourByOffset(-offset * (float)nLength2 + offset2 * (float)nLength1), 3);
		rectangle->SetCornerNode(node->GetNeighbourByOffset(-offset2 * (float)nLength3 - offset * (float)nLength2), 0);

#else
		const uint16 nVertexCount = 4;

		BMaxNodePtr nodes[nVertexCount] =
		{
			BMaxNodePtr(node), BMaxNodePtr(node), BMaxNodePtr(node), BMaxNodePtr(node)
		};

		RectanglePtr rectangle(new Rectangle(nodes, nFaceIndex));
		for (uint32 i = 0; i < nVertexCount; i++)
		{
			FindNeighbourFace(rectangle.get(), i, nFaceIndex);
			node->SetFaceUsed(nFaceIndex);
		}

		rectangle->CloneNodes();
		m_rectangles.push_back(rectangle);
#endif
	}

	void BMaxParser::FindNeighbourFace(Rectangle *rectangle, uint32 i, uint32 nFaceIndex)
	{
		const Vector3 *directionOffsetTable = Rectangle::DirectionOffsetTable;
		int nIndex = nFaceIndex * 4 + i;
		PE_ASSERT(nIndex < 24);
		const Vector3& offset = directionOffsetTable[nIndex];

		int nextI = nIndex + ((i == 3) ? -3 : 1);

		PE_ASSERT(nextI < 24);
		BMaxNode *fromNode = rectangle->GetFromNode(nextI);
		BMaxNode *toNode = rectangle->GetToNode(nextI);

		const Vector3& nextOffset = directionOffsetTable[nextI];
		BMaxNode *currentNode = fromNode;

		vector<BMaxNodePtr>nodes;

		if (fromNode)
		{
			do
			{
				BMaxNode *neighbourNode = currentNode->GetNeighbourByOffset(offset);
				if (!currentNode->isSolid() || neighbourNode == NULL || !neighbourNode->isSolid() || currentNode->materialCategory != neighbourNode->materialCategory || currentNode->GetColor() != neighbourNode->GetColor() || currentNode->GetBoneIndex() != neighbourNode->GetBoneIndex())
					return;
				BlockModel* neighbourCube = neighbourNode->GetBlockModel();

				if (neighbourCube && neighbourCube->GetVerticesCount() > 0 && neighbourNode->IsFaceNotUse(nFaceIndex))
					nodes.push_back(BMaxNodePtr(neighbourNode));
				else
					return;

				if (currentNode == toNode)
					break;
				currentNode = currentNode->GetNeighbourByOffset(nextOffset);
			} while (currentNode);
		}

		BMaxNode *newFromNode = fromNode->GetNeighbourByOffset(offset);
		BMaxNode *newToNode = toNode->GetNeighbourByOffset(offset);

		for (BMaxNodePtr nodePtr : nodes)
		{
			nodePtr->SetFaceUsed(nFaceIndex);
		}
		rectangle->UpdateNode(newFromNode, newToNode, nextI);
		FindNeighbourFace(rectangle, i, nFaceIndex);
	}

	void BMaxParser::CalculateLod(uint32 nMaxTriangleCount)
	{
		/*
		MergeCoplanerBlockFace(m_rectangles);
		//m_originRectangles = rectangles;

		if (fabs(m_fScale - 1.0f) > FLT_EPSILON)
		{
		for (RectanglePtr& rectangle : rectangles)
		{
		rectangle->ScaleVertices(m_fScale);
		}
		}

		vector<uint32> lodTable;
		GetLodTable(rectangles.size(), lodTable);
		for (uint16 i = 0;i < lodTable.size();i++)
		{
		uint32 nextFaceCount = lodTable[i];
		while (rectangles.size() > nextFaceCount)
		{
		PerformLod();
		rectangles.clear();
		MergeCoplanerBlockFace(rectangles);
		}
		if (fabs(m_fScale - 1.0f) > FLT_EPSILON)
		{
		for (RectanglePtr& rectangle : rectangles)
		{
		rectangle->ScaleVertices(m_fScale);
		}
		}
		m_lodRectangles[i] = rectangles;
		}
		*/

		//a rectangle generate two triangles
		while (m_rectangles.size() * 2 > nMaxTriangleCount)
		{
			PerformLod();
			MergeCoplanerBlockFace();
		}

	}

	void BMaxParser::GetLodTable(uint32 faceCount, vector<uint32>&lodTable)
	{
		if (faceCount >= 4000)
			lodTable.push_back(4000);
		if (faceCount >= 2000)
			lodTable.push_back(2000);
		if (faceCount >= 500)
			lodTable.push_back(500);
	}

	void BMaxParser::PerformLod()
	{
		m_nLodLevel++;

		CShapeAABB aabb;
		map<int64, BMaxNodePtr> nodesMap;

		int width = (int)m_blockAABB.GetWidth();
		int height = (int)m_blockAABB.GetHeight();
		int depth = (int)m_blockAABB.GetDepth();

		for (int direction = 0; direction <= 3; direction++)
		{
			int x = (int)m_centerPos[0];
			while (x >= -1 && x <= width)
			{
				for (int y = 0; y <= height; y += 2)
				{
					int z = (int)m_centerPos[2];
					while (z >= -1 && z <= depth)
					{
						CalculateLodNode(nodesMap, x, y, z);
						(direction & 1) == 0 ? z += 2 : z -= 2;
					}
				}
				if (direction >= 2)
					x += 2;
				else
					x -= 2;
			}
		}
		vector<BMaxNodePtr>nodes;

		for (auto iter = nodesMap.begin(); iter != nodesMap.end(); iter++)
		{
			nodes.push_back(iter->second);
		}
		CalculateAABB(nodes);
	}

	void BMaxParser::CalculateAABB(vector<BMaxNodePtr>&nodes)
	{
		m_blockAABB.SetEmpty();
		for (auto item : nodes)
		{
			BMaxNode *node = item.get();
			m_blockAABB.Extend(Vector3((float)node->x, (float)node->y, (float)node->z));
		}

		m_centerPos = m_blockAABB.GetCenter();
		m_centerPos.y = 0;
		m_centerPos.x = (m_blockAABB.GetWidth() + 1.f) * 0.5f;
		m_centerPos.z = (m_blockAABB.GetDepth() + 1.f) * 0.5f;

		// OUTPUT_LOG("center %f %f %f\n", m_centerPos[0], m_centerPos[1], m_centerPos[2]);
		const auto& vMin = m_blockAABB.GetMin();
		int offset_x = (int)vMin.x;
		int offset_y = (int)vMin.y;
		int offset_z = (int)vMin.z;

		m_nodes.clear();
		for (auto node : nodes)
		{
			node->x -= offset_x;
			node->y -= offset_y;
			node->z -= offset_z;
			InsertNode(node);
		}

		// OUTPUT_LOG("nodes count %d\n", m_nodes.size());
		if (m_bAutoScale && m_nLodLevel == 0)
		{
			float fMaxLength = Math::Max(Math::Max(m_blockAABB.GetHeight(), m_blockAABB.GetWidth()), m_blockAABB.GetDepth()) + 1.f;
			m_fScale = CalculateScale(fMaxLength);
			if (m_bHasBoneBlock)
			{
				// for animated models, it is by default 1-2 blocks high, for static models, it is 0-1 block high. 
				m_fScale *= 2.f;
			}
		}
	}

	void BMaxParser::CalculateLodNode(map<int64, BMaxNodePtr> &nodeMap, int x, int y, int z)
	{
		int32 cnt = 0;

		map<std::pair<int32, int>, int32> colorMap;
		map<int32, int32> boneMap;

		for (int16 dx = 0; dx <= 1; dx++)
		{
			for (int16 dy = 0; dy <= 1; dy++)
			{
				for (int16 dz = 0; dz <= 1; dz++)
				{
					int16 cx = x + dx;
					int16 cy = y + dy;
					int16 cz = z + dz;

					if (cx >= 0 && cy >= 0 && cz >= 0)
					{
						BMaxNode *node = GetNode(cx, cy, cz);
						if (node)
						{
							cnt++;
							bool hasFind = false;
							int boneIndex = node->GetBoneIndex();
							if (boneIndex >= 0)
							{
								BMaxFrameNode *myBone = m_bones[boneIndex].get();
								for (auto iter = boneMap.begin(); iter != boneMap.end(); iter++)
								{
									BMaxFrameNode *bone = m_bones[iter->first].get();
									if (boneIndex == iter->first || bone->IsAncestorOf(myBone))
									{
										iter->second++;
										hasFind = true;
										break;
									}
									else if (myBone->IsAncestorOf(bone))
									{
										boneMap.insert(make_pair(boneIndex, iter->second + 1));
										boneMap.erase(iter);
										hasFind = true;
										break;
									}
								}
								if (!hasFind)
								{
									boneMap.insert(make_pair(boneIndex, 1));
								}
							}

							++colorMap[std::make_pair((int32)node->GetColor(), node->materialCategory)];
						}
					}
				}
			}
		}

		if (cnt >= 4)
		{
			uint16 newX = (x + 1) / 2;
			uint16 newY = y / 2;
			uint16 newZ = (z + 1) / 2;
			uint64 index = GetNodeIndex(newX, newY, newZ);

			BMaxNodePtr node(new BMaxNode(this, newX, newY, newZ, 0, 0));

			int32 color = 0;
			auto itColor = std::max_element(colorMap.begin(), colorMap.end(), [](const decltype(colorMap)::value_type& a, const decltype(colorMap)::value_type& b)
			{
				return a.second < b.second;
			});

			if (itColor != colorMap.end())
			{
				color = itColor->first.first;
				node->materialCategory = itColor->first.second;
			}
			node->SetColor(color);

			int32 boneIndex = -1;
			auto itBone = std::max_element(boneMap.begin(), boneMap.end(), [](const std::pair<int32, int32>& a, const std::pair<int32, int32>& b)
			{
				return a.second < b.second;
			});
			if (itBone != boneMap.end())
				boneIndex = itBone->first;
			node->SetBoneIndex(boneIndex);

			if (nodeMap.find(index) == nodeMap.end())
			{
				nodeMap.insert(make_pair(index, node));
			}
		}
	}

	ModelGeoset* BMaxParser::AddGeoset()
	{
		ModelGeoset geoset;
		memset(&geoset, 0, sizeof(geoset));
		geoset.id = (uint16_t)m_geosets.size();
		m_geosets.push_back(geoset);
		return &(m_geosets.back());
	}

	ModelRenderPass* BMaxParser::AddRenderPass()
	{
		ModelRenderPass pass;
		pass.cull = true;
		pass.texanim = -1;
		pass.color = -1;
		pass.opacity = -1;
		m_renderPasses.push_back(pass);
		return &(m_renderPasses.back());
	}

	BMaxAnimGenerator* BMaxParser::GetAnimGenerator()
	{
		if (!m_pAnimGenerator)
			m_pAnimGenerator = new BMaxAnimGenerator(this);
		return m_pAnimGenerator;
	}

	// Sample occupancy at block centers. Store only cells touching a solid block,
	// including the one-cell halo needed to close the surface at coordinate zero.
	template <typename Emit>
	void BMaxParser::MarchSolidBlocks(Emit emit)
	{
		static const int corner[8][3] = {
			{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0},
			{0,0,1}, {1,0,1}, {1,1,1}, {0,1,1}
		};
		static const int edge[12][2] = {
			{0,1}, {1,2}, {2,3}, {3,0}, {4,5}, {5,6},
			{6,7}, {7,4}, {0,4}, {1,5}, {2,6}, {3,7}
		};
		const float scale = std::ldexp(m_fScale, m_nLodLevel);
		std::unordered_map<uint64, uint8> cells;
		for (const auto& item : m_nodes)
		{
			auto node = item.second.get();
			if (!node->isSolid())
				continue;
			for (int c = 0; c < 8; ++c)
			{
				auto key = GetNodeIndex(node->x + 1 - corner[c][0], node->y + 1 - corner[c][1], node->z + 1 - corner[c][2]);
				cells[key] |= 1 << c;
			}
		}
		auto occupied = [&](int x, int y, int z) -> int {
			auto node = GetBMaxNode(x, y, z);
			return node && node->isSolid();
		};
		auto gradient = [&](int x, int y, int z) {
			return Vector3(float(occupied(x-1,y,z) - occupied(x+1,y,z)),
				float(occupied(x,y-1,z) - occupied(x,y+1,z)),
				float(occupied(x,y,z-1) - occupied(x,y,z+1)));
		};
		for (const auto& cell : cells)
		{
			const auto& triangles = MarchingCubesTriangles[cell.second];
			if (triangles[0] < 0)
				continue;
			const int x = int(cell.first & 0xffff) - 1;
			const int y = int(cell.first >> 32) - 1;
			const int z = int((cell.first >> 16) & 0xffff) - 1;
			ModelVertex vertices[12]{};
			int categories[12]{};
			int prepared = 0;
			for (int i = 0; triangles[i] >= 0; i += 3)
			{
				for (int k = 0; k < 3; ++k)
				{
					int e = triangles[i+k];
					if (prepared & (1 << e))
						continue;
					prepared |= 1 << e;
					int a = edge[e][0], b = edge[e][1];
					if (!(cell.second & (1 << a)))
						std::swap(a, b);
					const int ax = x + corner[a][0], ay = y + corner[a][1], az = z + corner[a][2];
					const int bx = x + corner[b][0], by = y + corner[b][1], bz = z + corner[b][2];
					auto node = GetBMaxNode(ax, ay, az);
					auto& v = vertices[e];
					v.pos = (Vector3((ax+bx+1)*0.5f, (ay+by+1)*0.5f, (az+bz+1)*0.5f) - m_centerPos) * scale;
					v.normal = gradient(ax,ay,az) + gradient(bx,by,bz);
					if (v.normal.squaredLength() == 0.f)
						v.normal = Vector3(float(bx-ax), float(by-ay), float(bz-az));
					v.normal.normalise();
					v.color0 = node->GetColor();
					v.bones[0] = (uint8)(std::max)(0, node->GetBoneIndex());
					v.weights[0] = 255;
					categories[e] = node->materialCategory;
				}
				int a = triangles[i], b = triangles[i+1], c = triangles[i+2];
				int category = categories[b] == categories[c] ? categories[b] : categories[a];
				emit(vertices[a], vertices[c], vertices[b], category);
			}
		}
	}

	template <typename Emit>
	bool BMaxParser::BuildRealWorldSurface(Emit emit)
	{
		using namespace RealWorld::Surface;
		using RealWorld::Appearance;
		Style style = static_cast<Style>(m_realWorldStyle);
		const Appearance* plan = m_appearance;
		if (plan)
		{
			if (plan->kind == Appearance::Original) return false;
			if (plan->kind != Appearance::Automatic)
			{
				style = plan->kind == Appearance::Rigid ? Hard : Organic;
				m_animalSurface = plan->kind == Appearance::Creature ? AnimalAdaptive : AnimalDefault;
			}
			if (plan->finish != Appearance::Inherit)
				m_realWorldFinish = plan->finish == Appearance::Coat ? ModelRenderPass::BMaxDrawingCoat :
					plan->finish == Appearance::Scales ? ModelRenderPass::BMaxDrawingScales :
					plan->finish == Appearance::Paint ? ModelRenderPass::BMaxPaintCategory : 0;
		}
		auto animal = [&](const std::vector<Face>& input, AnimalSurface::Mode mode, const std::vector<FiberMark>& marks) {
			// A geoset can flush during emission. Set its finish before the first quad.
			const int previous = m_realWorldFinish;
			if (!previous && (!plan || plan->finish!=Appearance::Plain) &&
				(mode==AnimalSurface::Detect || mode==AnimalSurface::Adaptive))
				m_realWorldFinish = ModelRenderPass::BMaxDrawingCoat;
			m_hasAnimalSurface = AnimalSurface::build(input,mode,emit,marks,MaxQuads,plan);
			if (!m_hasAnimalSurface) m_realWorldFinish = previous;
			return m_hasAnimalSurface;
		};
		std::vector<Face> faces;
		if (m_realWorldRest)
		{
			// Nature and AnimModel are already exported as axis-aligned
			// rectangles with one owner bone per rectangle. Recover their
			// common lattice without changing the artist's bind transforms.
			const auto& rest = *m_realWorldRest;
			Vector3 lo = rest[0].pos;
			float pitch = FLT_MAX;
			for (size_t i = 0; i < rest.size(); ++i)
			{
				const auto& v = rest[i];
				const auto& base = rest[i & ~size_t(3)];
				if (v.weights[0] != 255 || v.bones[0] != base.bones[0])
					return false;
				Vector3 d = v.pos - rest[(i & ~size_t(3)) | ((i+1)&3)].pos;
				int axes = 0;
				for (int k = 0; k < 3; ++k)
				{
					if (!std::isfinite(v.pos[k]) || !std::isfinite(v.normal[k])) return false;
					lo[k] = (std::min)(lo[k],v.pos[k]);
					if (std::abs(d[k]) > .00001f)
					{
						pitch = (std::min)(pitch,std::abs(d[k]));
						++axes;
					}
				}
				if (axes != 1) return false;
			}
			m_centerPos = lo*(-1.f/pitch);
			m_fScale = pitch;
			for (size_t i = 0; i < rest.size(); i+=4)
			{
				const auto& base = rest[i];
				int low[] = {65536,65536,65536}, high[] = {0,0,0};
				for (int k = 0; k < 4; ++k)
				{
					for (int a = 0; a < 3; ++a)
					{
						float p = (rest[i+k].pos[a]-lo[a])/pitch;
						if (!(p >= 0.f && p <= 65535.f) || std::abs(p-std::round(p)) > .001f) return false;
						int cell = int(p+.5f);
						low[a] = (std::min)(low[a],cell);
						high[a] = (std::max)(high[a],cell);
					}
				}
				int axis = low[0] == high[0] ? 0 : low[1] == high[1] ? 1 : 2;
				int u = (axis+1)%3, v = (axis+2)%3;
				if (low[axis] != high[axis] || std::abs(base.normal[axis]) < .999f ||
					low[u] == high[u] || low[v] == high[v]) return false;
				bool positive = base.normal[axis] > 0;
				int side = axis*2+int(positive);
				// The exporter bakes occlusion into the four corner colors.
				// Recover the paint from their brightest sample. Applying all
				// four dark corners to the entire patch double-counts creases.
				uint32_t paint = 0xff000000u;
				for (int shift : {0,8,16})
				{
					uint32_t brightest = 0;
					for (int k = 0; k < 4; ++k)
						brightest = (std::max)(brightest,uint32_t((rest[i+k].color0>>shift)&255u));
					paint |= brightest << shift;
				}
				for (int x = low[u]; x < high[u]; ++x)
					for (int y = low[v]; y < high[v]; ++y)
					{
						if (faces.size() >= MaxFaces) return false;
						Face f = {{0,0,0},paint,(uint8)side,base.bones[0],0};
						f.cell[axis] = low[axis]-int(positive);
						f.cell[u] = x; f.cell[v] = y;
						faces.push_back(f);
					}
			}
			if (style == Organic && !joinParts(faces)) return false;
			if (style == Organic) stitchLimbs(faces);
			if (style == Organic && plan && (plan->kind==Appearance::Creature || plan->kind==Appearance::Automatic) &&
				animal(faces,plan->kind==Appearance::Creature ? AnimalSurface::Adaptive : AnimalSurface::Detect,{}))
				return true;
			return buildCage(faces,style,emit,MaxQuads,plan) != 0;
		}
		const bool detect = style == Auto;
		std::vector<FiberMark> marks;
		if (style == Auto)
		{
			for (const auto& pair : m_nodes)
				if (pair.second->materialCategory != 0) { style = Hard; break; }
			if (style == Auto && !m_bones.empty()) style = Organic;
		}
		for (auto& pair : m_nodes)
		{
			auto* node = pair.second.get();
			if (!node->isSolid()) continue;
			const int bone = (std::max)(0,node->GetBoneIndex());
			for (int side = 0; side < 6; ++side)
			{
				int pos[] = {node->x, node->y, node->z};
				pos[side/2] += (side&1) ? 1 : -1;
				auto* neighbor = GetBMaxNode(pos[0],pos[1],pos[2]);
				// Moving mechanical parts need their own closed end caps.
				if (neighbor && neighbor->isSolid() && (style != Hard ||
					bone == (std::max)(0,neighbor->GetBoneIndex()))) continue;
				if (faces.size() >= MaxFaces) return false;
				faces.push_back({{node->x,node->y,node->z},node->GetColor(),
					(uint8)side,(uint8)bone,(uint8)node->materialCategory});
				if (style!=Hard && (detect || m_animalSurface==AnimalAdaptive))
				{
					bool plate=neighbor && FiberMark::carpetSide(neighbor->template_id,neighbor->block_data)==side;
					if (plate || FiberMark::wool(node->template_id))
					{
						const auto& f=faces.back();
						marks.push_back({(f.corner(0)+f.corner(2))*.5f,f.normal(),
							plate ? neighbor->GetColor() : f.color,plate});
					}
				}
			}
		}
		if (style == Organic) stitchLimbs(faces);
		if (style != Hard && (detect || m_animalSurface != AnimalDefault))
		{
			auto mode = detect ? AnimalSurface::Detect : m_animalSurface==AnimalSkeleton ? AnimalSurface::Skeleton :
				m_animalSurface==AnimalParts ? AnimalSurface::Parts :
				m_animalSurface == AnimalField ? AnimalSurface::Field : AnimalSurface::Adaptive;
			if (animal(faces,mode,marks)) return true;
		}
		return buildCage(faces,style,emit,MaxQuads,plan) != 0;
	}

	void BMaxParser::FillVerticesAndIndices(int32 nMaxTriangleCount)
	{
		ModelGeoset* geoset = AddGeoset();
		// Keep indices local to the geoset while batching equal materials.
		vector<uint16> plain, metal, glass;
		auto indicesFor = [&](int category) -> vector<uint16>& {
			if (category == ModelRenderPass::BMaxGlassCategory) return glass;
			if (category == ModelRenderPass::BMaxMetalCategory) return metal;
			return plain;
		};
		auto flush = [&]() {
			for (int category : {0, (int)ModelRenderPass::BMaxMetalCategory, (int)ModelRenderPass::BMaxGlassCategory})
			{
				auto& indices = indicesFor(category);
				if (indices.empty()) continue;
				auto* pass = AddRenderPass();
				pass->geoset = geoset->id;
				pass->SetStartIndex((int)m_indices.size());
				// A finish applies only to ordinary vertex paint. Keep all
				// explicit glass and metal passes from the source model.
				pass->SetCategoryId(category ? category : m_realWorldFinish);
				pass->indexCount = (uint16)indices.size();
				if (category == ModelRenderPass::BMaxGlassCategory)
				{
					pass->blendmode = BM_ALPHA_BLEND;
					pass->nozwrite = true;
					pass->force_local_tranparency = true;
					pass->force_physics = true;
				}
				m_indices.insert(m_indices.end(), indices.begin(), indices.end());
				indices.clear();
			}
		};

		CShapeAABB aabb;
		int total_count = 0;
		int nStartVertex = 0;

		if (m_realWorldStyle)
		{
			using RealWorld::Surface::Vertex;
			RealWorld::Surface::VertexIndex corners;
			if (!BuildRealWorldSurface([&](const Vertex& a, const Vertex& b, const Vertex& c, const Vertex& d, int category) {
				if (geoset->icount + 6 >= 0xffff)
				{
					flush();
					corners.clear();
					geoset = AddGeoset();
					geoset->SetVertexStart((int)m_vertices.size());
				}
				auto& indices = indicesFor(category);
				uint16 quad[4];
				int corner = 0;
				for (const auto* v : {&a,&b,&c,&d})
				{
					auto entry = corners.insert(*v);
					quad[corner++] = entry.first;
					if (!entry.second) continue;
					ModelVertex mv{};
					mv.pos = (Vector3(v->p.x,v->p.y,v->p.z)-m_centerPos)*m_fScale;
					mv.normal = Vector3(v->n.x,v->n.y,v->n.z);
					mv.color0 = v->color;
					for (int k = 0; k < 4; ++k)
					{
						mv.bones[k] = v->bones[k];
						mv.weights[k] = v->weights[k];
					}
					m_vertices.push_back(mv);
					aabb.Extend(mv.pos);
				}
				for (int k : {0,1,2,0,2,3}) indices.push_back(quad[k]);
				geoset->icount += 6;
			})) return;
		}
		else if (UsesMarchingCubes())
		{
			MarchSolidBlocks([&](const ModelVertex& a, const ModelVertex& b, const ModelVertex& c, int category) {
				if (geoset->icount + 3 >= 0xffff)
				{
					flush();
					geoset = AddGeoset();
					geoset->SetVertexStart((int)m_vertices.size());
				}
				auto& indices = indicesFor(category);
				for (const auto* vertex : {&a, &b, &c})
				{
					indices.push_back((uint16)(m_vertices.size() - geoset->GetVertexStart()));
					m_vertices.push_back(*vertex);
					aabb.Extend(vertex->pos);
				}
				geoset->icount += 3;
			});
		}

		int nRootBoneIndex = 0;
		for (uint32 i = 0; i < m_rectangles.size(); i++)
		{
			Rectangle *rectangle = m_rectangles[i].get();
			BlockVertexCompressed* pVertices = rectangle->GetVertices();

			int nVertices = 4;
			int nIndexCount = 6;

			if ((nIndexCount + geoset->icount) >= 0xffff)
			{
				// break geoset, if it is too big
				flush();
				geoset = AddGeoset();
				geoset->SetVertexStart(total_count);
				nStartVertex = 0;
			}

			geoset->icount += nIndexCount;
			auto& indices = indicesFor(rectangle->GetFromNode(0)->materialCategory);

			uint8 vertex_weight = 0xff;

			for (int k = 0; k < nVertices; k++, pVertices++)
			{
				ModelVertex modelVertex;
				memset(&modelVertex, 0, sizeof(ModelVertex));
				pVertices->GetPosition(modelVertex.pos);
				pVertices->GetNormal(modelVertex.normal);

				modelVertex.color0 = pVertices->color2;
				//set bone and weight, only a single bone
				int nBoneIndex = rectangle->GetBoneIndexAt(k);
				// if no bone is found, use the default root bone
				modelVertex.bones[0] = (nBoneIndex != -1) ? nBoneIndex : nRootBoneIndex;
				modelVertex.weights[0] = vertex_weight;

				m_vertices.push_back(modelVertex);
				aabb.Extend(modelVertex.pos);
			}

			int start_index = nStartVertex;
			indices.push_back(start_index + 0);
			indices.push_back(start_index + 1);
			indices.push_back(start_index + 2);
			indices.push_back(start_index + 0);
			indices.push_back(start_index + 2);
			indices.push_back(start_index + 3);
			total_count += nVertices;
			nStartVertex += nVertices;
		}

		if (nMaxTriangleCount < 0)
		{
			for (auto& item : m_nodes)
			{
				BMaxNode* node = item.second.get();
				if (!node->isSolid() && node->GetParaXModel() == 0)
				{
					// for stairs, slabs, buttons, etc
					BlockModel* model = node->GetBlockModel();
					if (model != 0 && model->IsUniformLighting())
					{
						int nFromVertex = (int)m_vertices.size();

						int nVertices = model->GetVerticesCount();
						BlockVertexCompressed* pVertices = model->GetVertices();
						int nFace = model->GetFaceCount();

						int nIndexCount = nFace * 6;

						if ((nIndexCount + geoset->icount) >= 0xffff || nFromVertex + nVertices - geoset->GetVertexStart() > 0xffff)
						{
							// break geoset, if it is too big
							flush();
							geoset = AddGeoset();
							geoset->SetVertexStart((int32)m_vertices.size());
						}

						geoset->icount += nIndexCount;
						auto& indices = indicesFor(node->materialCategory);

						int nBoneIndex = node->GetBoneIndex();
						// if no bone is found, use the default root bone
						if (nBoneIndex == -1)
							nBoneIndex = nRootBoneIndex;
						uint8 vertex_weight = 0xff;

						for (int k = 0; k < nVertices; k++, pVertices++)
						{
							ModelVertex modelVertex;
							memset(&modelVertex, 0, sizeof(ModelVertex));
							pVertices->GetPosition(modelVertex.pos);
							modelVertex.pos *= m_fScale;
							pVertices->GetNormal(modelVertex.normal);
							modelVertex.color0 = pVertices->color2;
							//set bone and weight, only a single bone
							modelVertex.bones[0] = nBoneIndex;
							modelVertex.weights[0] = vertex_weight;

							m_vertices.push_back(modelVertex);
							aabb.Extend(modelVertex.pos);
						}

						int nVertexOffset = nFromVertex - geoset->GetVertexStart();
						for (int k = 0; k < nFace; k++)
						{
							int start_index = k * 4 + nVertexOffset;
							indices.push_back(start_index + 0);
							indices.push_back(start_index + 1);
							indices.push_back(start_index + 2);
							indices.push_back(start_index + 0);
							indices.push_back(start_index + 2);
							indices.push_back(start_index + 3);
						}
					}
				}
				else if (node->GetParaXModel())
				{
					// for BlockModel like bmax, x, etc
					int nBoneIndex = node->GetBoneIndex();
					// if no bone is found, use the default root bone
					if (nBoneIndex == -1)
						nBoneIndex = nRootBoneIndex;
					uint8 vertex_weight = 0xff;

					int nFromVertex = (int)m_vertices.size();
					CParaXModel* pModel = node->GetParaXModel();

					Matrix4 matLocalTrans;
					bool m_bHasTransform = node->HasTransform();
					if (m_bHasTransform)
					{
						matLocalTrans = node->GetTransform();
					}
					int nPasses = (int)pModel->passes.size();

					const Vector3& vCenter = GetCenterPos();
					Vector3 vOffset((float)node->x - vCenter.x + m_cellCenter, (float)node->y, (float)node->z - vCenter.z + m_cellCenter);

					int nModelVerticesCount = pModel->GetObjectNum().nVertices;
					for (int i = 0; i < nModelVerticesCount; i++)
					{
						auto ov = pModel->m_origVertices + i;
						ModelVertex modelVertex;
						memset(&modelVertex, 0, sizeof(ModelVertex));

						if (m_bHasTransform)
						{
							modelVertex.pos = (ov->pos*matLocalTrans + vOffset);
							modelVertex.normal = (ov->normal*matLocalTrans);
						}
						else
						{
							modelVertex.pos = (ov->pos + vOffset);
							modelVertex.normal = (ov->normal);
						}

						modelVertex.pos *= m_fScale;
						modelVertex.color0 = ov->color0;
						//set bone and weight, only a single bone
						modelVertex.bones[0] = nBoneIndex;
						modelVertex.weights[0] = vertex_weight;

						m_vertices.push_back(modelVertex);
						aabb.Extend(modelVertex.pos);
					}

					for (int nPass = 0; nPass < nPasses; nPass++)
					{
						ModelRenderPass &p = pModel->passes[nPass];
						if (pModel->showGeosets[p.geoset])
						{
							int nIndexCount = p.indexCount;
							int nIndexOffset = p.GetStartIndex();
							const int childBase = nFromVertex + p.GetVertexStart(pModel);
							// Material sorting can revisit an earlier child geoset.
							const int offset = childBase - geoset->GetVertexStart();
							if (offset < 0 || (offset > 0 && nFromVertex + nModelVerticesCount - geoset->GetVertexStart() > 0xffff) ||
								nIndexCount + geoset->icount >= 0xffff)
							{
								// break geoset, if it is too big
								flush();
								geoset = AddGeoset();
								geoset->SetVertexStart(childBase);
							}

							geoset->icount += nIndexCount;
							auto& indices = indicesFor(p.GetCategoryId());

							const int localBase = childBase - geoset->GetVertexStart();
							for (int i = 0; i < nIndexCount; ++i)
								indices.push_back((uint16)(localBase + pModel->m_indices[nIndexOffset + i]));
						}
					}
				}
			}
		}

		flush();
		std::stable_partition(m_renderPasses.begin(), m_renderPasses.end(),
			[](const ModelRenderPass& pass) { return pass.blendmode == BM_OPAQUE; });
		aabb.GetMin(m_minExtent);
		aabb.GetMax(m_maxExtent);
	}

	void BMaxParser::ClearModel()
	{
		m_geosets.clear();
		m_renderPasses.clear();
		m_indices.clear();
		m_vertices.clear();
	}

	void BMaxParser::FillParaXModelData(CParaXModel *pMesh, int32 nMaxTriangleCount)
	{
		if (pMesh == NULL)
		{
			return;
		}
		pMesh->m_objNum.nVertices = m_vertices.size();
		if (m_vertices.size() == 0)
			return;

		pMesh->m_objNum.nBones = m_bones.size();
		pMesh->m_objNum.nAnimations = m_bones.size() > 0 ? m_anims.size() : 0;
		pMesh->m_objNum.nIndices = m_indices.size();
		pMesh->m_header.minExtent = m_minExtent;
		pMesh->m_header.maxExtent = m_maxExtent;

		//pMesh->m_RenderMethod = CParaXModel::BMAX_MODEL;
		pMesh->SetRenderMethod(CParaXModel::BMAX_MODEL);
		pMesh->initVertices(m_vertices.size(), &(m_vertices[0]));
		pMesh->initIndices(m_indices.size(), &(m_indices[0]));

		if (m_bones.size() > 0)
		{
			pMesh->bones = new ParaEngine::Bone[m_bones.size()];
			for (int i = 0; i < (int)m_bones.size(); ++i)
			{
				Bone* pBone = m_bones[i]->GetBone();
				if (!pBone->rot.used && !pBone->scale.used && !pBone->trans.used)
				{
					pBone->SetStaticTransform(Matrix4::IDENTITY);
					pBone->bUsePivot = true;
				}
				pMesh->bones[i] = *pBone;
				if (pBone->nBoneID > 0)
					pMesh->m_boneLookup[pBone->nBoneID] = i;
				else if (pBone->IsAttachment())
				{
					pMesh->NewAttachment(true, pBone->GetAttachmentId(), i, pBone->bUsePivot ? pBone->pivot : Vector3::ZERO);
				}
			}
		}

		if (m_bones.size() > 0)
		{
			if (m_anims.size() > 0)
			{
				pMesh->anims = new ModelAnimation[m_anims.size()];
				memcpy(pMesh->anims, &(m_anims[0]), sizeof(ModelAnimation)*m_anims.size());
			}
			pMesh->animBones = true;
			pMesh->animated = true;
		}
		else
		{
			pMesh->animBones = false;
			pMesh->animated = false;
		}

		// add geoset (faces & indices)
		{
			pMesh->geosets = m_geosets;
			pMesh->passes = m_renderPasses;
		}

		if (pMesh->geosets.size() > 0)
		{
			pMesh->showGeosets = new bool[pMesh->geosets.size()];
			memset(pMesh->showGeosets, true, pMesh->geosets.size() * sizeof(bool));
		}

		if (nMaxTriangleCount < 0)
		{
			BuildGreedyPhysicsBoxes(pMesh);
			ExtractPhysicsJointDefsFromBones(pMesh);
			if (!m_sDefaultPhysicsProperty.empty())
			{
				pMesh->SetDefaultPhysicsProperty(m_sDefaultPhysicsProperty);
			}
		}
	}

	void BMaxParser::BuildGreedyPhysicsBoxes(CParaXModel* pMesh)
	{
		if (!pMesh || m_nodes.empty())
			return;

		struct GridCoord
		{
			int16 x, y, z;
			int16 boneIdx;
			uint16 templateId;
		};
		std::vector<GridCoord> coords;
		coords.reserve(m_nodes.size());

		for (auto& kv : m_nodes)
		{
			BMaxNode* node = kv.second.get();
			if (!node || node->template_id == TransparentBlockId)
				continue;
			if (!node->isSolid() && node->GetBlockModel() == nullptr && node->GetParaXModel() == nullptr)
				continue;
			GridCoord gc;
			gc.x = node->x;
			gc.y = node->y;
			gc.z = node->z;
			gc.boneIdx = (int16)node->GetBoneIndex();
			gc.templateId = (uint16)node->template_id;
			coords.push_back(gc);
		}

		if (coords.empty())
			return;

		std::sort(coords.begin(), coords.end(), [](const GridCoord& a, const GridCoord& b) {
			if (a.y != b.y) return a.y < b.y;
			if (a.z != b.z) return a.z < b.z;
			return a.x < b.x;
		});

		std::unordered_set<uint64> consumed;
		consumed.reserve(coords.size() * 2);

		auto isCompatible = [&](int x, int y, int z, int16 boneIdx) -> bool {
			if (x < 0 || y < 0 || z < 0)
				return false;
			uint64 idx = GetNodeIndex((uint16)x, (uint16)y, (uint16)z);
			if (consumed.find(idx) != consumed.end())
				return false;
			BMaxNode* n = GetNode((uint16)x, (uint16)y, (uint16)z);
			if (!n || n->template_id == TransparentBlockId)
				return false;
			if (!n->isSolid() && n->GetBlockModel() == nullptr && n->GetParaXModel() == nullptr)
				return false;
			return ((int16)n->GetBoneIndex()) == boneIdx;
		};

		float fScale = m_fScale;
		if (m_nLodLevel > 0)
			fScale *= (float)pow(2, m_nLodLevel);

		std::vector<ParaXPhysicsBox> boxes;
		for (const auto& seed : coords)
		{
			uint64 seedIdx = GetNodeIndex((uint16)seed.x, (uint16)seed.y, (uint16)seed.z);
			if (consumed.find(seedIdx) != consumed.end())
				continue;

			int x0 = seed.x, x1 = seed.x;
			int y0 = seed.y, y1 = seed.y;
			int z0 = seed.z, z1 = seed.z;

			while (isCompatible(x1 + 1, y0, z0, seed.boneIdx))
				++x1;

			bool canExpandZ = true;
			while (canExpandZ)
			{
				for (int x = x0; x <= x1; ++x)
				{
					if (!isCompatible(x, y0, z1 + 1, seed.boneIdx))
					{
						canExpandZ = false;
						break;
					}
				}
				if (canExpandZ)
					++z1;
			}

			bool canExpandY = true;
			while (canExpandY)
			{
				for (int z = z0; z <= z1 && canExpandY; ++z)
				{
					for (int x = x0; x <= x1; ++x)
					{
						if (!isCompatible(x, y1 + 1, z, seed.boneIdx))
						{
							canExpandY = false;
							break;
						}
					}
				}
				if (canExpandY)
					++y1;
			}

			for (int y = y0; y <= y1; ++y)
				for (int z = z0; z <= z1; ++z)
					for (int x = x0; x <= x1; ++x)
						consumed.insert(GetNodeIndex((uint16)x, (uint16)y, (uint16)z));

			Vector3 minCorner((float)x0 - m_centerPos.x,
				(float)y0,
				(float)z0 - m_centerPos.z);
			Vector3 maxCorner((float)(x1 + 1) - m_centerPos.x,
				(float)(y1 + 1),
				(float)(z1 + 1) - m_centerPos.z);

			ParaXPhysicsBox box;
			box.m_center = (minCorner + maxCorner) * (0.5f * fScale);
			box.m_halfExtents = (maxCorner - minCorner) * (0.5f * fScale);
			box.m_boneIndex = seed.boneIdx;
			box.m_templateId = seed.templateId;
			boxes.push_back(box);
		}

		// Cap compound child count at 64 for pathological high-detail sculptures (keep largest volume boxes + AABB fallback if exceeded)
		if (boxes.size() > 64)
		{
			std::sort(boxes.begin(), boxes.end(), [](const ParaXPhysicsBox& a, const ParaXPhysicsBox& b) {
				float volA = a.m_halfExtents.x * a.m_halfExtents.y * a.m_halfExtents.z;
				float volB = b.m_halfExtents.x * b.m_halfExtents.y * b.m_halfExtents.z;
				return volA > volB;
			});
			boxes.resize(64);
		}

		pMesh->SetPhysicsBoxes(boxes);
	}

	void BMaxParser::ExtractPhysicsJointDefsFromBones(CParaXModel* pMesh)
	{
		if (!pMesh || m_bones.empty())
			return;

		std::vector<ParaXPhysicsJointDef> joints;
		joints.reserve(m_bones.size());

		for (size_t i = 0; i < m_bones.size(); ++i)
		{
			BMaxFrameNode* pFrame = m_bones[i].get();
			if (!pFrame || !pFrame->GetBone())
				continue;

			Bone* pBone = pFrame->GetBone();
			std::string lowerName = pBone->GetName();
			std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);

			ParaXPhysicsJointDef jd;
			jd.m_name = pBone->GetName();
			jd.m_pivot = pBone->pivot;
			jd.m_axis = pFrame->GetAxis();
			if (jd.m_axis.squaredLength() < 1e-6f)
				jd.m_axis = Vector3::UNIT_Y;
			jd.m_boneIndex = (int16)i;
			jd.m_parentBoneIndex = (int16)pFrame->GetParentBoneIndex();

			if (lowerName.find("slider") != std::string::npos ||
				lowerName.find("elevator") != std::string::npos ||
				lowerName.find("piston") != std::string::npos)
			{
				jd.m_constraintType = 2; // ConstraintType_Slider
			}
			else if (lowerName.find("spring") != std::string::npos ||
				lowerName.find("bounce") != std::string::npos)
			{
				jd.m_constraintType = 6; // ConstraintType_Spring
			}
			else
			{
				jd.m_constraintType = 1; // ConstraintType_Hinge (default for BoneBlock axles)
			}

			joints.push_back(jd);
		}

		pMesh->SetPhysicsJointDefs(joints);
	}

	int BMaxParser::GetBoneIndex(uint16 x, uint16 y, uint16 z)
	{
		int nBoneIndex = -1;
		BMaxNode* pBone = GetNode(x, y, z);
		if (pBone && pBone->ToBoneNode())
		{
			nBoneIndex = pBone->GetBoneIndex();
		}
		return nBoneIndex;
	}

	bool BMaxParser::ReadValue(BMaxXMLElement* node, const char* name, int32_t& value)
	{
		if (node)
		{
			const char* attr = node->Attribute(name);
			if (attr)
			{
				value = atoi(attr);
				return true;
			}
		}
		return false;
	}
	bool BMaxParser::ReadValue(BMaxXMLElement* node, const char* name, float& value)
	{
		if (node)
		{
			const char* attr = node->Attribute(name);
			if (attr)
			{
				value = (float)atof(attr);
				return true;
			}
		}
		return false;
	}
	bool BMaxParser::ReadValue(BMaxXMLElement* node, const char* name, Vector3& value)
	{
		if (node)
		{
			const char* attr = node->Attribute(name);
			std::string attr_str;
			if (attr)
			{
				attr_str = attr;
				std::vector<std::string> ids;
				StringHelper::split(attr_str, ",", ids);
				if (ids.size() > 2)
				{
					value.x = (float)atof(ids[0].c_str());
					value.y = (float)atof(ids[1].c_str());
					value.z = (float)atof(ids[2].c_str());
					return true;
				}
			}
		}
		return false;
	}
	bool BMaxParser::ReadValue(BMaxXMLElement* node, const char* name, std::string& value)
	{
		if (node)
		{
			const char* attr = node->Attribute(name);
			if (attr)
			{
				value = attr;
				return true;
			}
		}
		return false;
	}
	bool BMaxParser::ReadValue(BMaxXMLElement* node, const char* name, Vector4& value)
	{
		if (node)
		{
			const char* attr = node->Attribute(name);
			std::string attr_str;
			if (attr)
			{
				attr_str = attr;
				std::vector<std::string> ids;
				StringHelper::split(attr_str, ",", ids);
				if (ids.size() > 3)
				{
					value.x = (float)atof(ids[0].c_str());
					value.y = (float)atof(ids[1].c_str());
					value.z = (float)atof(ids[2].c_str());
					value.w = (float)atof(ids[3].c_str());
					return true;
				}
			}
		}
		return false;
	}

	int BMaxParser::GetNameAppearanceCount(const std::string& name, bool bAdd /*= true*/)
	{
		int nLastAppearance = 0;
		auto iter = m_name_occurances.find(name);
		if (iter != m_name_occurances.end())
		{
			nLastAppearance = iter->second;
		}
		if (bAdd)
		{
			m_name_occurances[name] = nLastAppearance + 1;
		}
		return nLastAppearance;
	}

	void BMaxParser::ParseBlockAnimations(BMaxXMLDocument& doc)
	{
		BMaxXMLElement* element = doc.FirstChildElement("pe:blocktemplate");
		if (element != NULL)
		{
			BMaxXMLElement* blockanimations_element = element->FirstChildElement("pe:blockanimations");
			if (blockanimations_element != NULL)
			{
				for (BMaxXMLNode* pChild = blockanimations_element->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
				{
					BMaxXMLElement* pElement = pChild->ToElement();
					if (pElement)
					{
						ParseBlockAnimationSet(pElement);
					}
				}
			}
		}
	}
	void BMaxParser::ParseBlockAnimationSet(BMaxXMLElement* node)
	{
		if (node == NULL)
		{
			return;
		}
		ModelAnimation anim;
		memset(&anim, 0, sizeof(ModelAnimation));
		anim.timeStart = 0;
		int32_t duration;
		if (ReadValue(node, "duration", duration))
		{
			anim.timeEnd = duration;

			m_bHasAnimation = true;
		}
		anim.animID = m_anims.size();
		m_anims.push_back(anim);

		for (BMaxXMLNode* pChild = node->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
		{
			BMaxXMLElement* pElement = pChild->ToElement();
			if (pElement)
			{
				ParseBlockAnimation(pElement);
			}
		}

	}
	void BMaxParser::ParseBlockAnimation(BMaxXMLElement* node)
	{
		if (node == NULL)
		{
			return;
		}
		int x;
		int y;
		int z;
		auto index = GetIndexFromXmlElement(node, "frame_id", x, y, z);
		if (index > -1)
		{
			int nIndex = 0;
			for (BMaxXMLNode* pChild = node->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
			{
				BMaxXMLElement* pElement = pChild->ToElement();
				if (pElement)
				{
					ParseBlockAnimationKeys(x, y, z, pElement, nIndex);
					nIndex++;
				}
			}
		}
	}
	void BMaxParser::ParseBlockAnimationKeys(uint16 x, uint16 y, uint16 z, BMaxXMLElement* node, int nIndex)
	{
		int bone_index = GetBoneIndex(x, y, z);
		if (bone_index > -1)
		{
			ParaEngine::Bone & bone = *(m_bones[bone_index]->GetBone());
			bone.flags = ParaEngine::Bone::BONE_USE_PIVOT;
			bone.calc = true;
			std::string value;
			if (ReadValue(node, "property", value))
			{
				for (BMaxXMLNode* pChild = node->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
				{
					BMaxXMLElement* pElement = pChild->ToElement();
					if (pElement)
					{
						ParseBlockAnimationKey(pElement, &bone, value);
					}
				}
				int nAnimId = nIndex;
				bone.scale.ranges.resize(nAnimId + 1, AnimRange(0, 0));
				bone.trans.ranges.resize(nAnimId + 1, AnimRange(0, 0));
				bone.rot.ranges.resize(nAnimId + 1, AnimRange(0, 0));
				bone.scale.ranges[nAnimId] = AnimRange(0, bone.scale.times.size() - 1);
				bone.trans.ranges[nAnimId] = AnimRange(0, bone.trans.times.size() - 1);
				bone.rot.ranges[nAnimId] = AnimRange(0, bone.rot.times.size() - 1);
			}
		}
	}
	void BMaxParser::ParseBlockAnimationKey(BMaxXMLElement* node, Bone* bone, const std::string propertyType)
	{
		if (node == NULL || bone == NULL)
		{
			return;
		}
		if (propertyType == "position")
		{
			bone->trans.used = true;
			int time;
			Vector3 value;
			if (ReadValue(node, "time", time) && ReadValue(node, "value", value))
			{
				bone->trans.times.push_back(time);
				bone->trans.data.push_back(value);
			}
		}
		if (propertyType == "rotation")
		{
			bone->rot.used = true;
			int time;
			Vector4 value;
			if (ReadValue(node, "time", time) && ReadValue(node, "value", value))
			{
				bone->rot.times.push_back(time);
				Quaternion rot(value.x, value.y, value.z, value.w);
				bone->rot.data.push_back(rot);
			}
		}
		if (propertyType == "scale")
		{
			bone->scale.used = true;
			int time;
			Vector3 value;
			if (ReadValue(node, "time", time) && ReadValue(node, "value", value))
			{
				bone->scale.times.push_back(time);
				bone->scale.data.push_back(value);
			}
		}
	}

	BMaxFrameNode* BMaxParser::GetFrameNode(int16 x, int16 y, int16 z)
	{
		BMaxNode* pNode = GetBMaxNode(x, y, z);
		if (pNode)
			return pNode->ToBoneNode();
		else
			return NULL;
	}

	void BMaxParser::ParseBlockFrames()
	{
		// calculate parent bones
		for (auto bone : m_bones)
			bone->UpdatePivot();
		// calculate parent bones
		for (auto bone : m_bones)
			bone->GetParentBone(true);
		// set bone name
		for (auto bone : m_bones)
			bone->AutoSetBoneName();

		GetAnimGenerator()->FillAnimations();

		// create animation
		//CreateDefaultAnimations();
	}

	void BMaxParser::CalculateBoneWeightForBlock(BMaxFrameNode* pBoneNode, BMaxNode* node, bool bMustBeSameColor)
	{
		std::stack<BMaxNode*> nodeStack;
		if (node)
			nodeStack.push(node);

		while (!nodeStack.empty())
		{
			auto cur = nodeStack.top();
			nodeStack.pop();

			if (!cur->HasBoneWeight()
				&& cur->template_id != BoneBlockId
				&& (!bMustBeSameColor || cur->GetColor() == pBoneNode->GetColor()))
			{
				cur->SetBoneIndex(pBoneNode->GetBoneIndex());
				for (int i = 0; i < 6; i++)
				{
					auto neighbour = cur->GetNeighbour((BlockDirection::Side)i);
					if (neighbour)
						nodeStack.push(neighbour);
				}
			}
		}
	}

	void BMaxParser::CalculateBoneSkin(BMaxFrameNode* pBoneNode)
	{
		if (pBoneNode->HasBoneWeight())
			return;
		// ensures that parent bone node is always calculated before child node. 
		BMaxFrameNode* pParentBoneNode = pBoneNode->GetParent();
		if (pParentBoneNode && !pParentBoneNode->HasBoneWeight())
			CalculateBoneSkin(pParentBoneNode);

		// add current bone to skin.
		pBoneNode->SetBoneIndex(pBoneNode->GetBoneIndex());

		// calculate bone color if not. 
		DWORD bone_color = pBoneNode->GetColor();

		// add other blocks connected to the bone recursively. 
		BlockDirection::Side mySide = BlockDirection::GetBlockSide(pBoneNode->block_data);
		for (int i = 0; i < 6; i++)
		{
			BlockDirection::Side side = BlockDirection::GetBlockSide(i);
			if (mySide != side)
			{
				CalculateBoneWeightForBlock(pBoneNode, pBoneNode->GetNeighbour(side));
			}
		}
	}

	int BMaxParser::FindRootBoneIndex()
	{
		for (auto pBone : m_bones)
		{
			if (!pBone->HasParent())
				return pBone->GetBoneIndex();
		}
		return 0;
	}


	void BMaxParser::CalculateBoneWeightFromNeighbours(BMaxNode* node)
	{
#ifdef USE_RECURSION_FOR_BONEWEIGHT_CALCULATION
		if (node != NULL && !node->HasBoneWeight())
		{
			bool bFoundBone = false;
			for (int i = 0; i < 6 && !bFoundBone; i++)
			{
				BlockDirection::Side side = BlockDirection::GetBlockSide(i);
				BMaxNode* pNeighbourNode = node->GetNeighbour(side);
				if (pNeighbourNode && pNeighbourNode->HasBoneWeight())
				{
					node->SetBoneIndex(pNeighbourNode->GetBoneIndex());
					bFoundBone = true;
				}
			}
			if (bFoundBone)
			{
				for (int i = 0; i < 6; i++)
				{
					BlockDirection::Side side = BlockDirection::GetBlockSide(i);
					BMaxNode* pNeighbourNode = node->GetNeighbour(side);
					if (pNeighbourNode && !pNeighbourNode->HasBoneWeight())
					{
						CalculateBoneWeightFromNeighbours(pNeighbourNode);
					}
				}
			}
		}
#else
		std::stack<BMaxNode*> nodeStack;
		if (node)
			nodeStack.push(node);

		while (!nodeStack.empty())
		{
			auto cur = nodeStack.top();
			nodeStack.pop();

			if (!cur->HasBoneWeight())
			{
				bool bFoundBone = false;
				for (int i = 0; i < 6 && !bFoundBone; i++)
				{
					BlockDirection::Side side = BlockDirection::GetBlockSide(i);
					BMaxNode* pNeighbourNode = cur->GetNeighbour(side);
					if (pNeighbourNode && pNeighbourNode->HasBoneWeight())
					{
						cur->SetBoneIndex(pNeighbourNode->GetBoneIndex());
						bFoundBone = true;
					}
				}
				if (bFoundBone)
				{
					for (int i = 0; i < 6; i++)
					{
						BlockDirection::Side side = BlockDirection::GetBlockSide(i);
						BMaxNode* pNeighbourNode = cur->GetNeighbour(side);
						if (pNeighbourNode && !pNeighbourNode->HasBoneWeight())
						{
							nodeStack.push(pNeighbourNode);
						}
					}
				}
			}
		}
#endif
	}

	void BMaxParser::CalculateBoneWeights()
	{
		// pass 1: calculate all blocks directly connected to bone block and share the same bone color
		for (auto bone : m_bones)
		{
			CalculateBoneSkin(bone.get());
		}

		// pass 2: from remaining blocks, calculate blocks which are connected to bones, but with different colors to those bones. 
		for (auto bone : m_bones)
		{
			BlockDirection::Side mySide = BlockDirection::GetBlockSide(bone->block_data);
			for (int i = 0; i < 6; i++)
			{
				BlockDirection::Side side = BlockDirection::GetBlockSide(i);
				if (mySide != side)
				{
					CalculateBoneWeightForBlock(bone.get(), bone->GetNeighbour(side), false);
				}
			}
		}

		// pass 3: from remaining blocks, calculate blocks which are connected to other binded blocks, but with different colors to those blocks.
		for (auto& item : m_nodes)
		{
			CalculateBoneWeightFromNeighbours(item.second.get());
		}
	}

	void BMaxParser::CreateDefaultAnimations()
	{
		m_bHasAnimation = true;

		// static animation 0
		ModelAnimation anim;
		memset(&anim, 0, sizeof(ModelAnimation));
		anim.timeStart = 0;
		anim.timeEnd = 0;
		anim.animID = 0;
		m_anims.push_back(anim);

		// walk animations 
		AutoAddWalkAnimation(ANIM_WALK, 4000, 5000, 4.0f, true);
		AutoAddWalkAnimation(ANIM_WALKBACKWARDS, 13000, 14000, 4.0f, false);
	}

	bool BMaxParser::IsFileNameRecursiveLoaded(const std::string& filename)
	{
		if (!filename.empty())
		{
			if (GetFilename() == filename)
				return true;
			else if (GetParent())
			{
				return GetParent()->IsFileNameRecursiveLoaded(filename);
			}
		}
		return false;
	}

	void BMaxParser::AddAnimation(const ModelAnimation& anim)
	{
		m_anims.push_back(anim);
	}

	int BMaxParser::GetAnimationsCount()
	{
		return (int)m_anims.size();
	}

	void BMaxParser::AutoAddWalkAnimation(int nAnimID, int nStartTime, int nEndTime, float fMoveSpeed, bool bMoveForward)
	{
		ModelAnimation anim;
		memset(&anim, 0, sizeof(ModelAnimation));
		anim.timeStart = nStartTime;
		anim.timeEnd = nEndTime;
		anim.animID = nAnimID;
		anim.moveSpeed = fMoveSpeed;
		int animIndex = (int)m_anims.size();
		int nAnimLength = anim.timeEnd - anim.timeStart;
		for (auto bone : m_bones)
		{
			Bone* pBone = bone->GetBone();
			if (pBone->GetName().find("wheel") != string::npos)
			{
				Vector3 vAxis = bone->GetAxis();
				Quaternion q;
				pBone->rot.used = true;
				int nFirstRotSize = (int)pBone->rot.times.size();

				// for wheels, add rotation animation. 
				q.FromAngleAxis(Radian(0.f), vAxis);
				pBone->rot.times.push_back(anim.timeStart);
				pBone->rot.data.push_back(q);

				float fRotSign = (vAxis.z > 0) ? 1.f : -1.f;
				if (!bMoveForward)
					fRotSign = -fRotSign;
				q.FromAngleAxis(Radian(3.14f*fRotSign), vAxis);
				pBone->rot.times.push_back(anim.timeStart + nAnimLength / 2);
				pBone->rot.data.push_back(q);

				q.FromAngleAxis(Radian(6.28f*fRotSign), vAxis);
				pBone->rot.times.push_back(anim.timeStart + nAnimLength);
				pBone->rot.data.push_back(q);

				pBone->rot.ranges.resize(animIndex + 1, AnimRange(0, 0));
				pBone->rot.ranges[animIndex] = AnimRange(nFirstRotSize, max(nFirstRotSize, (int)pBone->rot.times.size() - 1));
			}
		}
		m_anims.push_back(anim);
	}

	CParaXModel* BMaxParser::CreateGetRefModel(const std::string& sFilename)
	{
		auto it = m_refModels.find(sFilename);
		if (it != m_refModels.end())
		{
			return it->second.get();
		}
		std::string sExt = CParaFile::GetFileExtension(sFilename);
		if (sExt == "bmax")
		{
			ref_ptr<CParaXModel> pModel;

			std::string sFullFilename = CGlobals::GetWorldInfo()->GetWorldDirectory() + sFilename;
			CParaFile file;
			if (file.OpenFile(sFullFilename.c_str()))
			{
				BMaxParser parser(sFilename.c_str(), this);
				parser.Load(file.getBuffer(), file.getSize());
				pModel.reset(parser.ParseParaXModel());
			}
			else
			{
				OUTPUT_LOG("warn: can not find referenced bmax file %s \n", sFilename.c_str());
			}

			m_refModels[sFilename] = pModel;
			return pModel.get();
		}
		if (sExt == "x")
		{
			ref_ptr<CParaXModel> pModel;

			std::string sFullFilename = CGlobals::GetWorldInfo()->GetWorldDirectory() + sFilename;
			CParaFile file;
			if (file.OpenFile(sFullFilename.c_str()))
			{
				CParaXSerializer serializer;
				serializer.SetFilename(sFullFilename);
				pModel.reset((CParaXModel*)serializer.LoadParaXMesh(file));
			}
			else
			{
				OUTPUT_LOG("warn: can not find referenced x file %s \n", sFilename.c_str());
			}

			m_refModels[sFilename] = pModel;
			return pModel.get();
		}
		return NULL;
	}

	void BMaxParser::SetMergeCoplanerBlockFace(bool val)
	{
		m_bMergeCoplanerBlockFace = val;
	}


}

