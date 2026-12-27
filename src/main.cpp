#include "PCH.h"

#include "Runtime.h"

namespace
{
	void OnSKSEMessage(SKSE::MessagingInterface::Message* msg)
	{
		switch (msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			OInf::Runtime::OnPostLoad();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			OInf::Runtime::OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kNewGame:
			OInf::Runtime::OnNewGame();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			OInf::Runtime::OnPreLoadGame();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			OInf::Runtime::OnPostLoadGame();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
	SKSE::Init(skse);
	SKSE::GetMessagingInterface()->RegisterListener(OnSKSEMessage);
	return true;
}
