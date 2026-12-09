#ifndef NDPluginInventory_H
#define NDPluginInventory_H

#include <string>
#include <vector>
#include <map>

#include <NDPluginAPI.h>

/** Process-wide registry of NDPlugin instances.
  *
  * Every NDPluginDriver registers itself here at construction; its plugin type,
  * device prefix $(P) and PV prefix $(P)$(R) are filled in via setters as they become
  * known.  When the IOC reaches the running state one PVAccess structure is published
  * per device prefix, on the channel $(P) + "Plugins_RBV" (the suffix can be changed with
  * the NDPluginInventorySetPvSuffix iocsh command before iocInit).  Plugins are keyed
  * by plugin type and then port name, and a plugin whose PV prefix extends another plugin's PV prefix
  * (e.g. "13SIM1:Proc1:TIFF:" under "13SIM1:Proc1:") is nested as a child of that plugin.
  * This lets clients discover which plugins exist and what their PVs are,
  * without any knowledge of the (site specific) IOC startup configuration.
  */
namespace NDPluginInventory {

/** Information about a single registered plugin instance. */
struct RegisteredPlugin {
    std::string portName;     /**< asyn port name, e.g. "ROI1" */
    std::string pluginType;   /**< plugin class name, e.g. "NDPluginROI" */
    std::string devicePrefix; /**< EPICS device prefix $(P), e.g. "13SIM1:" */
    std::string pvPrefix;     /**< EPICS record prefix $(P)$(R), e.g. "13SIM1:ROI1:" */
};

/** A plugin and the plugins nested under it by PV prefix. */
struct InventoryNode {
    RegisteredPlugin plugin;
    std::vector<InventoryNode> children;
};

/** Top-level plugins of one device, keyed by plugin type. */
typedef std::map<std::string, std::vector<InventoryNode> > PluginTree;

/** Plugin trees keyed by device prefix $(P). */
typedef std::map<std::string, PluginTree> Inventory;

NDPLUGIN_API void registerPlugin(const std::string& portName);
NDPLUGIN_API void unregisterPlugin(const std::string& portName);
NDPLUGIN_API void setPluginType(const std::string& portName, const std::string& pluginType);
NDPLUGIN_API void setDevicePrefix(const std::string& portName, const std::string& devicePrefix);
NDPLUGIN_API void setPvPrefix(const std::string& portName, const std::string& pvPrefix);

/** Returns the current inventory; plugins without a device prefix are omitted. */
NDPLUGIN_API Inventory getInventory();

} // namespace NDPluginInventory

#endif
