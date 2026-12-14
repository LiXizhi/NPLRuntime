float bayer2(float2 p) {return 2*p.x+3*p.y-4*p.x*p.y;}
float bayer4(float2 pixel) {
    // Screen quads can start half a texel before the viewport. Keep the 4x4 pattern periodic for negative UVs.
    float2 p=frac(floor(pixel)*0.25)*4.0;
    return (4*bayer2(fmod(p,2))+bayer2(floor(p*0.5))+0.5)/16;
}
// Evaluate both coverage masks from the same viewport pixel. Equality belongs to far.
bool distantWins(float farZ,float nearZ,float2 pixel,float4 band)
{
    if (farZ<=0.0001) return false;
    if (nearZ<=0.0001) return true;
    if (abs(farZ-nearZ)<band.z && nearZ>=band.x-band.y && nearZ<=band.x)
        return bayer4(pixel)>=saturate((band.x-nearZ)/band.y);
    return farZ<nearZ;
}
