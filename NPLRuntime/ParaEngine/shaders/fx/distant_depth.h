float bayer2(float2 p) {return 2*p.x+3*p.y-4*p.x*p.y;}
float bayer4(float2 pixel) {
    float2 p=floor(pixel);
    return (4*bayer2(fmod(p,2))+bayer2(fmod(floor(p*0.5),2))+0.5)/16;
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
