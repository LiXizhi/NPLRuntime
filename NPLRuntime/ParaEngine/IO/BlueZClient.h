#pragma once

namespace ParaEngine
{
	void BlueZDiscover(NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result);
	void BlueZGatt(const std::string& cmd, NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result);
	void BlueZPump(double session);
}
