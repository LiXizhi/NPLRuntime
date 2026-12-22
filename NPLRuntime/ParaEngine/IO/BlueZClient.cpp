// Linux desktop BLE client. The two callers are dedicated NPL workers.
#ifdef PARA_HAS_BLUEZ
#include "ParaEngine.h"
#include "NPLRuntime.h"
#include "NPLTable.h"
#include "NPLHelper.h"
#include "INPLRuntimeState.h"
#include "BlueZClient.h"
#include <gio/gio.h>
#include <map>
#include <memory>
#include <thread>

namespace ParaEngine
{
namespace
{
	constexpr const char* Adapter = "org.bluez.Adapter1";
	constexpr const char* Device = "org.bluez.Device1";
	constexpr const char* Service = "org.bluez.GattService1";
	constexpr const char* Characteristic = "org.bluez.GattCharacteristic1";
	constexpr const char* Properties = "org.freedesktop.DBus.Properties";
	using Value = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
	Value Take(GVariant* v) { return Value(v, &g_variant_unref); }
	using Objects = std::map<std::string, Value>;

	std::string Text(GVariant* dict, const char* key, const char* format = "&s")
	{
		const char* s = nullptr;
		return g_variant_lookup(dict, key, format, &s) ? s : "";
	}

	bool Flag(GVariant* dict, const char* key)
	{
		gboolean value = false;
		return g_variant_lookup(dict, key, "b", &value) && value;
	}

	// Independent bus clients keep discovery filters and notification subscriptions
	// separate from the desktop's own Bluetooth settings.
	struct Bus
	{
		std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> connection{ nullptr, g_object_unref };
		const char* error = "unavailable";

		Bus()
		{
			auto address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
			if (!address) return;
			const auto flags = GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
				G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION);
			connection.reset(g_dbus_connection_new_for_address_sync(address, flags, nullptr, nullptr, nullptr));
			g_free(address);
			if (connection) g_dbus_connection_set_exit_on_close(connection.get(), FALSE);
		}

		Value Call(const std::string& path, const char* iface, const char* method,
			GVariant* args = nullptr, int timeout = 1800)
		{
			if (!connection)
			{
				if (args) g_variant_unref(g_variant_ref_sink(args));
				return Take(nullptr);
			}
			GError* e = nullptr;
			auto v = Take(g_dbus_connection_call_sync(connection.get(), "org.bluez", path.c_str(), iface,
				method, args, nullptr, G_DBUS_CALL_FLAGS_NONE, timeout, nullptr, &e));
			if (e)
			{
				char* remote = g_dbus_error_get_remote_error(e);
				error = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ? "timeout" :
					(remote && (g_str_has_suffix(remote, ".AccessDenied") || g_str_has_suffix(remote, ".NotAuthorized") ||
						g_str_has_suffix(remote, ".NotPermitted"))) ? "denied" : "unavailable";
				g_free(remote);
				g_error_free(e);
			}
			return v;
		}

		Objects List()
		{
			Objects result;
			auto v = Call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
			if (!v || !g_variant_is_of_type(v.get(), G_VARIANT_TYPE("(a{oa{sa{sv}}})"))) return result;
			auto objects = Take(g_variant_get_child_value(v.get(), 0));
			GVariantIter it;
			g_variant_iter_init(&it, objects.get());
			const char* path;
			GVariant* interfaces;
			while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &interfaces))
				result.emplace(path, Take(interfaces));
			return result;
		}

		Value DeviceProperties(const std::string& path)
		{
			auto v = Call(path, Properties, "GetAll", g_variant_new("(s)", Device));
			return Take(v && g_variant_is_of_type(v.get(), G_VARIANT_TYPE("(a{sv})")) ? g_variant_get_child_value(v.get(), 0) : nullptr);
		}
	};

	Value Interface(const Objects::value_type& object, const char* name)
	{
		return Take(g_variant_lookup_value(object.second.get(), name, G_VARIANT_TYPE("a{sv}")));
	}

	std::string PoweredAdapter(const Objects& objects)
	{
		for (const auto& obj : objects)
		{
			auto a = Interface(obj, Adapter);
			if (a && Flag(a.get(), "Powered")) return obj.first;
		}
		return {};
	}

	int CharacteristicFlags(GVariant* dict)
	{
		auto flags = Take(g_variant_lookup_value(dict, "Flags", G_VARIANT_TYPE("as")));
		if (!flags) return 0;
		int bits = 0;
		const char* flag;
		GVariantIter it;
		g_variant_iter_init(&it, flags.get());
		while (g_variant_iter_next(&it, "&s", &flag))
		{
			if (!strcmp(flag, "read")) bits |= 2;
			if (!strcmp(flag, "write-without-response")) bits |= 4;
			if (!strcmp(flag, "write")) bits |= 8;
			if (!strcmp(flag, "notify")) bits |= 16;
			if (!strcmp(flag, "indicate")) bits |= 32;
		}
		return bits;
	}

	struct GattClient
	{
		using Endpoint = std::pair<std::string, std::string>;
		struct Attribute { std::string path; int flags; };
		std::map<Endpoint, Attribute> attributes;
		std::map<std::string, Endpoint> subscriptions;
		Bus bus;
		std::string path;
		double session = 0;
		bool ownsConnection = false;
		GMainContext* context = g_main_context_new();
		guint signal = 0;

		~GattClient()
		{
			Close();
			g_main_context_unref(context);
		}

		void Close()
		{
			session = 0;
			if (signal)
			{
				g_dbus_connection_signal_unsubscribe(bus.connection.get(), signal);
				signal = 0;
			}
			for (const auto& pair : subscriptions)
				bus.Call(pair.first, Characteristic, "StopNotify", nullptr, 500);
			if (ownsConnection) bus.Call(path, Device, "Disconnect", nullptr, 1500);
			ownsConnection = false;
			path.clear();
			attributes.clear();
			subscriptions.clear();
		}

		void Enumerate(NPL::NPLObjectProxy& result)
		{
			const auto objects = bus.List();
			int index = 0;
			for (const auto& obj : objects)
			{
				auto service = Interface(obj, Service);
				if (!service || Text(service.get(), "Device", "&o") != path) continue;
				const auto uuid = Text(service.get(), "UUID");
				auto& row = result["services"][++index];
				row["uuid"] = uuid;
				int j = 0;
				for (const auto& child : objects)
				{
					if (child.first.compare(0, obj.first.size(), obj.first)) continue;
					auto ch = Interface(child, Characteristic);
					if (!ch || Text(ch.get(), "Service", "&o") != obj.first) continue;
					const auto id = Text(ch.get(), "UUID");
					const int flags = CharacteristicFlags(ch.get());
					auto& item = row["characteristics"][++j];
					item["uuid"] = id;
					item["properties"] = double(flags);
					attributes.emplace(Endpoint{uuid, id}, Attribute{child.first, flags});
				}
			}
			if (!index) result["limited"] = true;
		}

		const char* Connect(NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result)
		{
			Close();
			const std::string address = msg["id"];
			const auto objects = bus.List();
			const auto adapter = PoweredAdapter(objects);
			if (adapter.empty() || address.empty()) return bus.error;
			for (const auto& obj : objects)
			{
				auto device = Interface(obj, Device);
				if (!device || Text(device.get(), "Adapter", "&o") != adapter ||
					g_ascii_strcasecmp(Text(device.get(), "Address").c_str(), address.c_str())) continue;
				path = obj.first;
				if (!Flag(device.get(), "Connected"))
				{
					ownsConnection = true;
					if (!bus.Call(path, Device, "Connect", nullptr, 14000)) return bus.error;
				}
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(7);
				do
				{
					auto props = bus.DeviceProperties(path);
					if (!props) return bus.error;
					if (!Flag(props.get(), "Connected")) return "disconnected";
					if (Flag(props.get(), "ServicesResolved"))
					{
						Enumerate(result);
						session = (double)msg["request"];
						return "connected";
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(120));
				} while (std::chrono::steady_clock::now() < deadline);
				return "timeout";
			}
			return "unavailable";
		}

		static bool HexValue(GVariant* value, NPL::NPLObjectProxy& result)
		{
			gsize size = 0;
			auto bytes = static_cast<const guint8*>(g_variant_get_fixed_array(value, &size, 1));
			if (size > 512) return false;
			std::string hex;
			hex.reserve(size * 2);
			const char digits[] = "0123456789abcdef";
			for (size_t i = 0; i < size; ++i)
			{
				hex += digits[bytes[i] >> 4];
				hex += digits[bytes[i] & 15];
			}
			result["hex"] = hex;
			return true;
		}

		bool Read(NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result)
		{
			const std::string service = msg["service"], id = msg["characteristic"];
			auto it = attributes.find({service, id});
			if (it == attributes.end() || !(it->second.flags & 2)) return false;
			auto reply = bus.Call(it->second.path, Characteristic, "ReadValue", g_variant_new("(a{sv})", nullptr), 3000);
			if (!reply || !g_variant_is_of_type(reply.get(), G_VARIANT_TYPE("(ay)"))) return false;
			auto bytes = Take(g_variant_get_child_value(reply.get(), 0));
			return HexValue(bytes.get(), result);
		}

		static void Changed(GDBusConnection*, const char*, const char* object, const char*, const char*,
			GVariant* params, gpointer data)
		{
			auto& self = *static_cast<GattClient*>(data);
			auto it = self.subscriptions.find(object);
			if (!self.session || it == self.subscriptions.end() ||
				!g_variant_is_of_type(params, G_VARIANT_TYPE("(sa{sv}as)"))) return;
			auto changed = Take(g_variant_get_child_value(params, 1));
			auto value = Take(g_variant_lookup_value(changed.get(), "Value", G_VARIANT_TYPE("ay")));
			NPL::NPLObjectProxy event;
			if (!value || !HexValue(value.get(), event)) return;
			event["channel"] = "gatt";
			event["status"] = "notification";
			event["request"] = self.session;
			event["service"] = it->second.first;
			event["characteristic"] = it->second.second;
			std::string reply;
			NPL::NPLHelper::NPLTableToString("msg", event, reply);
			auto main = NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState();
			if (main) main->Activate_async("script/ide/System/os/BluetoothDiscovery.lua", reply.c_str(), (int)reply.size());
		}

		bool Subscribe(const Endpoint& key)
		{
			auto it = attributes.find(key);
			if (it == attributes.end() || !(it->second.flags & (16 | 32))) return false;
			const auto& endpoint = it->second.path;
			if (subscriptions.count(endpoint)) return true;
			if (!signal)
			{
				// This context is drained only by the NPL GATT worker.
				g_main_context_push_thread_default(context);
				signal = g_dbus_connection_signal_subscribe(bus.connection.get(), "org.bluez", Properties,
					"PropertiesChanged", nullptr, Characteristic, G_DBUS_SIGNAL_FLAGS_NONE, Changed, this, nullptr);
				g_main_context_pop_thread_default(context);
			}
			if (!signal || !bus.Call(endpoint, Characteristic, "StartNotify")) return false;
			subscriptions.emplace(endpoint, key);
			return true;
		}

		bool Write(NPL::NPLObjectProxy& msg)
		{
			const std::string service = msg["service"], id = msg["characteristic"], hex = msg["hex"];
			const auto it = attributes.find({service, id});
			if (it == attributes.end() || hex.empty() || hex.size() > 1024 || hex.size() % 2) return false;
			const bool response = (it->second.flags & 8) != 0;
			if (!response && (!(it->second.flags & 4) ||
				msg["allowWithoutResponse"].GetType() != NPL::NPLObjectBase::NPLObjectType_Bool ||
				!(bool)msg["allowWithoutResponse"])) return false;
			std::vector<guint8> bytes;
			for (size_t i = 0; i < hex.size(); i += 2)
			{
				int high = g_ascii_xdigit_value(hex[i]), low = g_ascii_xdigit_value(hex[i + 1]);
				if (high < 0 || low < 0) return false;
				bytes.push_back(guint8(high * 16 + low));
			}
			if (msg["notifyCharacteristic"].GetType() == NPL::NPLObjectBase::NPLObjectType_String &&
				!Subscribe({service, (std::string)msg["notifyCharacteristic"]})) return false;
			auto array = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, bytes.data(), bytes.size(), 1);
			GVariantBuilder options;
			g_variant_builder_init(&options, G_VARIANT_TYPE("a{sv}"));
			g_variant_builder_add(&options, "{sv}", "type", g_variant_new_string(response ? "request" : "command"));
			return bool(bus.Call(it->second.path, Characteristic, "WriteValue",
				g_variant_new("(@aya{sv})", array, &options), 3000));
		}
	};

	thread_local std::unique_ptr<GattClient> client;
}

void BlueZDiscover(NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result)
{
	Bus bus;
	const auto adapter = PoweredAdapter(bus.List());
	result["status"] = "unavailable";
	if (adapter.empty()) return;
	GVariantBuilder filter;
	g_variant_builder_init(&filter, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&filter, "{sv}", "Transport", g_variant_new_string("le"));
	if (!bus.Call(adapter, Adapter, "SetDiscoveryFilter", g_variant_new("(a{sv})", &filter)) ||
		!bus.Call(adapter, Adapter, "StartDiscovery"))
	{
		result["status"] = bus.error;
		return;
	}
	const int seconds = msg["scanSeconds"].toInt();
	std::this_thread::sleep_for(std::chrono::seconds(seconds > 0 && seconds <= 30 ? seconds : 6));
	const auto objects = bus.List();
	bus.Call(adapter, Adapter, "StopDiscovery");
	if (objects.empty()) return;
	int index = 1;
	for (const auto& obj : objects)
	{
		auto device = Interface(obj, Device);
		if (!device || Text(device.get(), "Adapter", "&o") != adapter) continue;
		gint16 rssi = 0;
		// Cached, disconnected devices without any advertising data are not scan results.
		if (!g_variant_lookup(device.get(), "RSSI", "n", &rssi) && !Flag(device.get(), "Connected")) continue;
		auto& row = result["devices"][index++];
		row["id"] = Text(device.get(), "Address");
		row["name"] = Text(device.get(), "Name");
		row["addressType"] = Text(device.get(), "AddressType") == "random" ? 1.0 : 0.0;
		if (rssi >= -127 && rssi <= 20) row["rssi"] = double(rssi);
	}
	result["status"] = "ok";
}

void BlueZPump(double session)
{
	if (!client || client->session != session) return;
	for (int i = 0; i < 32 && g_main_context_iteration(client->context, FALSE); ++i) {}
}

void BlueZGatt(const std::string& cmd, NPL::NPLObjectProxy& msg, NPL::NPLObjectProxy& result)
{
	const auto session = (double)msg["request"];
	if (cmd == "gattConnect")
	{
		client = std::make_unique<GattClient>();
		result["status"] = client->Connect(msg, result);
		if (!client->session) client.reset();
	}
	else if (!client || client->session != session)
		result["status"] = "disconnected";
	else if (cmd == "gattWrite")
		result["status"] = client->Write(msg) ? "written" : "writeFailed";
	else if (cmd == "gattRead")
		result["status"] = client->Read(msg, result) ? "read" : "readFailed";
	else
	{
		auto props = cmd == "gattStatus" ? client->bus.DeviceProperties(client->path) : Take(nullptr);
		if (props && Flag(props.get(), "Connected")) result["status"] = "alive";
		else
		{
			client.reset();
			result["status"] = "disconnected";
		}
	}
}
}
#endif
