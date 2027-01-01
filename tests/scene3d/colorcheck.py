"""Test the fast and fallback compositing paths in an isolated QA world."""
import time


def compare_color_paths(npl, save, out, extension):
    """Compare full frames with one frozen pose, preserving the original NPL methods."""
    from PIL import Image, ImageChops, ImageStat
    npl("""
        local scene = Scene3DCourtyard.scene
        scene:pause(true)
        local f = GameLogic.GetShaderManager():GetFancyShader()
        local original = f.OnRenderHighWithHDR
        local get = ParaTerrain.GetBlockAttributeObject
        local attr = get()
        local function legacy()
            return {
                GetField=function(_,key,default)
                    if key=="DeferredSceneColorBound" then return false end
                    return attr:GetField(key,default)
                end,
                GetChild=function(_,...) return attr:GetChild(...) end,
                SetField=function(_,...) return attr:SetField(...) end,
            }
        end
        Scene3DCourtyard.originalHDR = original
        f.OnRenderHighWithHDR = function(self,...)
            if Scene3DCourtyard.legacy then ParaTerrain.GetBlockAttributeObject=legacy end
            local ok,err=pcall(original,self,...)
            ParaTerrain.GetBlockAttributeObject=get
            if not ok then Scene3DCourtyard.renderError=tostring(err) end
        end
        return true
    """)
    def take(name, legacy):
        npl(f'Scene3DCourtyard.legacy={str(legacy).lower()} return true')
        time.sleep(.5)
        direct = npl("""
            assert(not Scene3DCourtyard.renderError,Scene3DCourtyard.renderError)
            return GameLogic.GetShaderManager():GetFancyShader().directColor
        """)
        assert direct == (not legacy), name
        path = out/(name+extension)
        save(path)
        with Image.open(path) as capture:
            return capture.convert("RGB")
    try:
        fast=take("direct", False)
        fallback=take("copies", True)
        repeat=take("repeat", False)
        def difference(image):
            return ImageStat.Stat(ImageChops.difference(fast,image)).mean
        delta,noise=difference(fallback),difference(repeat)
        print("Frozen direct vs copies, repeat MAE", delta, noise, flush=True)
        assert max(noise)<1 and max(delta)<1, "inspect frozen color captures"
    finally:
        npl("""
            GameLogic.GetShaderManager():GetFancyShader().OnRenderHighWithHDR=Scene3DCourtyard.originalHDR
            Scene3DCourtyard.originalHDR=nil
            Scene3DCourtyard.legacy=nil
            Scene3DCourtyard.renderError=nil
            Scene3DCourtyard.scene:pause(false)
            return true
        """)
