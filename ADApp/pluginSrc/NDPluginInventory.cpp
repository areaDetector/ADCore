/*
 * NDPluginInventory.cpp
 *
 * Process-wide registry of NDPlugin instances, published as one PVAccess
 * structure per device prefix.  See NDPluginInventory.h for details.
 *
 * The PVA backend is selected at compile time: PVXS is preferred, falling back
 * to pvDatabase/pvData.
 */

#include <algorithm>
#include <cctype>
#include <cstdio>

#include <epicsMutex.h>
#include <epicsGuard.h>
#include <errlog.h>
#include <initHooks.h>
#include <iocsh.h>

#include "NDPluginInventory.h"

#if defined(WITH_PVXS)
  #include <pvxs/data.h>
  #include <pvxs/sharedpv.h>
  #include <pvxs/server.h>
  #include <pvxs/iochooks.h>
#elif defined(WITH_PVA)
  #include <pv/pvData.h>
  #include <pv/pvDatabase.h>
  #include <pv/channelProviderLocal.h>
#endif

// Must come after all external headers, or Windows DLL builds dllexport their symbols.
#include <epicsExport.h>

namespace {

using NDPluginInventory::RegisteredPlugin;
using NDPluginInventory::InventoryNode;
using NDPluginInventory::PluginTree;

// Mutex to protect updates to the plugin registry list.
epicsMutex& mutex() {
    static epicsMutex m;
    return m;
}

// Vector storing all registered plugins.  Access to this vector must be protected by the mutex.
// Plugins are initially added with just port names at construction, and then their
// type, device prefix and PV prefix are populated later via setter functions. At iocInit() this
// vector is restructured into per-device-prefix plugin trees and published over PVAccess.
std::vector<RegisteredPlugin>& registry() {
    static std::vector<RegisteredPlugin> r;
    return r;
}


/**
 * Search for a plugin in the registry by its port name.
 * 
 * \param[in] portName The asyn port name of the plugin to find.
 * \return An iterator to the plugin if found, or registry().end() if not found
 */
std::vector<RegisteredPlugin>::iterator findPlugin(const std::string& portName)
{
    std::vector<RegisteredPlugin>& regs = registry();
    std::vector<RegisteredPlugin>::iterator it = regs.begin();
    for (; it != regs.end(); ++it) {
        if (it->portName == portName) break;
    }
    return it;
}

/**
 * Convert a plugin type string into a valid structure field name.
 * 
 * \param[in] type The plugin type string to convert.
 * \return A valid structure field name derived from the plugin type string.
 */
std::string toFieldName(const std::string& type)
{
    std::string name = type;
    for (size_t i = 0; i < name.size(); ++i) {
        char c = name[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_';
        if (!ok) name[i] = '_';
    }
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) name = "_" + name;
    return name;
}

bool isSeparator(char c)
{
    return !isalnum(static_cast<unsigned char>(c));
}

// True if child's PV prefix extends parent's by at least one whole name segment.
bool isParentPrefix(const std::string& parent, const std::string& child)
{
    if (parent.empty() || parent.size() >= child.size()) return false;
    if (child.compare(0, parent.size(), parent) != 0) return false;
    return isSeparator(parent[parent.size() - 1]) || isSeparator(child[parent.size()]);
}

// Index of each plugin's parent (the longest matching PV prefix), or -1 for top-level plugins.
std::vector<int> findParents(const std::vector<RegisteredPlugin>& plugins)
{
    std::vector<int> parents(plugins.size(), -1);
    for (size_t i = 0; i < plugins.size(); ++i) {
        for (size_t j = 0; j < plugins.size(); ++j) {
            if (!isParentPrefix(plugins[j].pvPrefix, plugins[i].pvPrefix)) continue;
            if (parents[i] < 0 || plugins[j].pvPrefix.size() > plugins[parents[i]].pvPrefix.size()) {
                parents[i] = (int)j;
            }
        }
    }
    return parents;
}

InventoryNode buildNode(const std::vector<RegisteredPlugin>& plugins,
                        const std::vector<int>& parents, size_t index)
{
    InventoryNode node;
    node.plugin = plugins[index];
    for (size_t i = 0; i < plugins.size(); ++i) {
        if (parents[i] == (int)index) node.children.push_back(buildNode(plugins, parents, i));
    }
    return node;
}

PluginTree byType(const std::vector<InventoryNode>& nodes)
{
    PluginTree tree;
    for (size_t i = 0; i < nodes.size(); ++i) {
        tree[nodes[i].plugin.pluginType].push_back(nodes[i]);
    }
    return tree;
}

} // anonymous namespace

namespace NDPluginInventory {

/**
 * Register a plugin in the process-wide inventory.
 * 
 * \param[in] portName The asyn port name of the plugin to register.
 */
void registerPlugin(const std::string& portName)
{
    epicsGuard<epicsMutex> guard(mutex());
    if (findPlugin(portName) == registry().end()) {
        RegisteredPlugin plugin;
        plugin.portName = portName;
        registry().push_back(plugin);
    }
}

/**
 * Unregister a plugin from the process-wide inventory.
 * 
 * \param[in] portName The asyn port name of the plugin to unregister.
 */
void unregisterPlugin(const std::string& portName)
{
    epicsGuard<epicsMutex> guard(mutex());
    std::vector<RegisteredPlugin>::iterator it = findPlugin(portName);
    if (it != registry().end()) {
        registry().erase(it);
    }
}


/**
 * Set the plugin type for a registered plugin.
 * 
 * \param[in] portName The asyn port name of the plugin to update.
 * \param[in] pluginType The type of the plugin to set.
 */
void setPluginType(const std::string& portName, const std::string& pluginType)
{
    epicsGuard<epicsMutex> guard(mutex());
    std::vector<RegisteredPlugin>::iterator it = findPlugin(portName);
    if (it != registry().end()) {
        it->pluginType = pluginType;
    }
}

/**
 * Set the device prefix $(P) for a registered plugin.
 *
 * \param[in] portName The asyn port name of the plugin to update.
 * \param[in] devicePrefix The device prefix to set for the plugin.
 */
void setDevicePrefix(const std::string& portName, const std::string& devicePrefix)
{
    epicsGuard<epicsMutex> guard(mutex());
    std::vector<RegisteredPlugin>::iterator it = findPlugin(portName);
    if (it != registry().end()) {
        it->devicePrefix = devicePrefix;
    }
}

/**
 * Set the PV prefix $(P)$(R) for a registered plugin.
 * 
 * \param[in] portName The asyn port name of the plugin to update.
 * \param[in] pvPrefix The PV prefix to set for the plugin.
 */
void setPvPrefix(const std::string& portName, const std::string& pvPrefix)
{
    epicsGuard<epicsMutex> guard(mutex());
    std::vector<RegisteredPlugin>::iterator it = findPlugin(portName);
    if (it != registry().end()) {
        it->pvPrefix = pvPrefix;
    }
}

/**
 * Group the registered plugins by device prefix, then within each device nest plugins
 * under the plugin whose PV prefix they extend, keying top-level plugins by type.
 * 
 * \return The inventory keyed by device prefix.
 */
Inventory getInventory()
{
    std::map<std::string, std::vector<RegisteredPlugin> > byDevice;
    {
        epicsGuard<epicsMutex> guard(mutex());
        std::vector<RegisteredPlugin>& regs = registry();
        for (std::vector<RegisteredPlugin>::const_iterator it = regs.begin(); it != regs.end(); ++it) {
            // No prefix means the plugin's records were never loaded, so it has no PVs to advertise.
            if (it->devicePrefix.empty()) continue;
            RegisteredPlugin plugin = *it;
            if (plugin.pluginType.empty()) plugin.pluginType = "Unknown";
            byDevice[plugin.devicePrefix].push_back(plugin);
        }
    }

    Inventory inventory;
    for (std::map<std::string, std::vector<RegisteredPlugin> >::const_iterator it = byDevice.begin();
         it != byDevice.end(); ++it) {
        const std::vector<RegisteredPlugin>& plugins = it->second;
        std::vector<int> parents = findParents(plugins);
        PluginTree& tree = inventory[it->first];
        for (size_t i = 0; i < plugins.size(); ++i) {
            if (parents[i] < 0) tree[plugins[i].pluginType].push_back(buildNode(plugins, parents, i));
        }
    }
    return inventory;
}

} // namespace NDPluginInventory

namespace {

#if defined(WITH_PVA) && !defined(WITH_PVXS)

class InventoryRecord;
typedef std::tr1::shared_ptr<InventoryRecord> InventoryRecordPtr;

// Minimal PVRecord wrapper around a pre-built PVStructure.
class InventoryRecord : public epics::pvDatabase::PVRecord {
public:
    static InventoryRecordPtr create(const std::string& name,
                                     epics::pvData::PVStructurePtr const & pvStructure)
    {
        InventoryRecordPtr rec(new InventoryRecord(name, pvStructure));
        if (!rec->init()) rec.reset();
        return rec;
    }
    virtual bool init() { initPVRecord(); return true; }
    virtual void process() {}
private:
    InventoryRecord(const std::string& name, epics::pvData::PVStructurePtr const & pvStructure)
        : epics::pvDatabase::PVRecord(name, pvStructure) {}
};

#endif

class InventoryPublisher {
public:
    InventoryPublisher()
        : suffix_("Plugins_RBV")
    {
#if defined(WITH_PVA) && !defined(WITH_PVXS)
        // Register the pvDatabase "local" provider now, before iocInit, so the PVA
        // server includes it when it reads EPICS_PVAS_PROVIDER_NAMES during iocInit.
        // Without this the provider is first created at publish() (after iocInit) and
        // the server never serves the inventory channel.
        epics::pvDatabase::getChannelProviderLocal();
#endif
    }

    void setSuffix(const std::string& suffix) { suffix_ = suffix; }

    // Builds one structure per device prefix and (re)serves each on $(P) + suffix.
    void publish()
    {
        NDPluginInventory::Inventory inventory = NDPluginInventory::getInventory();
        for (NDPluginInventory::Inventory::const_iterator it = inventory.begin();
             it != inventory.end(); ++it) {
            std::string channel = it->first + suffix_;
            printf("NDPluginInventory: publishing plugin inventory on %s\n", channel.c_str());
            serve(channel, it->second);
        }
    }

private:

    // Each level is a structure keyed by plugin type, then by port name, holding
    // {portName, pvPrefix, children}.  Structures (not arrays) let every plugin
    // have its own children type.
#if defined(WITH_PVXS)
    static std::vector<pvxs::Member> treeMembers(const PluginTree& tree)
    {
        std::vector<pvxs::Member> types;
        for (PluginTree::const_iterator it = tree.begin(); it != tree.end(); ++it) {
            std::vector<pvxs::Member> ports;
            for (size_t i = 0; i < it->second.size(); ++i) {
                const InventoryNode& node = it->second[i];
                ports.push_back(pvxs::members::Struct(toFieldName(node.plugin.portName), {
                    pvxs::members::String("portName"),
                    pvxs::members::String("pvPrefix"),
                    pvxs::members::Struct("children", treeMembers(byType(node.children))),
                }));
            }
            types.push_back(pvxs::members::Struct(toFieldName(it->first), ports));
        }
        return types;
    }

    static void fillTree(pvxs::Value parent, const PluginTree& tree)
    {
        for (PluginTree::const_iterator it = tree.begin(); it != tree.end(); ++it) {
            pvxs::Value ports = parent[toFieldName(it->first)];
            for (size_t i = 0; i < it->second.size(); ++i) {
                const InventoryNode& node = it->second[i];
                pvxs::Value elem = ports[toFieldName(node.plugin.portName)];
                elem["portName"] = node.plugin.portName;
                elem["pvPrefix"] = node.plugin.pvPrefix;
                fillTree(elem["children"], byType(node.children));
            }
        }
    }

    void serve(const std::string& channel, const PluginTree& tree)
    {
        pvxs::Value root = pvxs::TypeDef(pvxs::TypeCode::Struct, "", treeMembers(tree)).create();
        fillTree(root, tree);

        std::map<std::string, pvxs::server::SharedPV>::iterator pv = pvs_.find(channel);
        if (pv == pvs_.end()) {
            pv = pvs_.insert(std::make_pair(channel, pvxs::server::SharedPV::buildReadonly())).first;
            pvxs::ioc::server().addPV(channel, pv->second);
        }
        if (pv->second.isOpen()) {
            pv->second.close();
        }
        pv->second.open(root);
    }
#elif defined(WITH_PVA)
    static epics::pvData::StructureConstPtr treeType(const PluginTree& tree)
    {
        using namespace epics::pvData;
        FieldBuilderPtr types = getFieldCreate()->createFieldBuilder();
        for (PluginTree::const_iterator it = tree.begin(); it != tree.end(); ++it) {
            FieldBuilderPtr ports = getFieldCreate()->createFieldBuilder();
            for (size_t i = 0; i < it->second.size(); ++i) {
                const InventoryNode& node = it->second[i];
                ports->add(toFieldName(node.plugin.portName), getFieldCreate()->createFieldBuilder()
                    ->add("portName", pvString)
                    ->add("pvPrefix", pvString)
                    ->add("children", treeType(byType(node.children)))
                    ->createStructure());
            }
            types->add(toFieldName(it->first), ports->createStructure());
        }
        return types->createStructure();
    }

    static void fillTree(epics::pvData::PVStructurePtr const & parent, const PluginTree& tree)
    {
        using namespace epics::pvData;
        for (PluginTree::const_iterator it = tree.begin(); it != tree.end(); ++it) {
            PVStructurePtr ports = parent->getSubField<PVStructure>(toFieldName(it->first));
            for (size_t i = 0; i < it->second.size(); ++i) {
                const InventoryNode& node = it->second[i];
                PVStructurePtr elem = ports->getSubField<PVStructure>(toFieldName(node.plugin.portName));
                elem->getSubField<PVString>("portName")->put(node.plugin.portName);
                elem->getSubField<PVString>("pvPrefix")->put(node.plugin.pvPrefix);
                fillTree(elem->getSubField<PVStructure>("children"), byType(node.children));
            }
        }
    }

    void serve(const std::string& channel, const PluginTree& tree)
    {
        using namespace epics::pvData;

        PVStructurePtr pvStructure = getPVDataCreate()->createPVStructure(treeType(tree));
        fillTree(pvStructure, tree);

        epics::pvDatabase::PVDatabasePtr master = epics::pvDatabase::PVDatabase::getMaster();
        if (master->findRecord(channel)) {
            master->removeRecord(master->findRecord(channel));
        }
        InventoryRecordPtr record = InventoryRecord::create(channel, pvStructure);
        if (record) {
            master->addRecord(record);
        }
    }
#endif

    std::string suffix_;
#if defined(WITH_PVXS)
    std::map<std::string, pvxs::server::SharedPV> pvs_;
#endif
};

InventoryPublisher* thePublisher = NULL;
bool iocInitStarted = false;

InventoryPublisher* publisher()
{
    if (!thePublisher) thePublisher = new InventoryPublisher();
    return thePublisher;
}

void inventoryInitHook(initHookState state)
{
    if (state == initHookAtIocBuild) {
        iocInitStarted = true;
    } else if (state == initHookAfterIocRunning) {
        publisher()->publish();
    }
}

} // anonymous namespace


/** Set the suffix appended to each device prefix $(P) to form the inventory
  * channel name (default "Plugins_RBV").  Optional; must be called before iocInit.
  */
extern "C" int NDPluginInventorySetPvSuffix(const char *pvSuffix)
{
    if (!pvSuffix || !*pvSuffix) {
        errlogPrintf("NDPluginInventorySetPvSuffix: a PV suffix is required\n");
        return -1;
    }
    if (iocInitStarted) {
        errlogPrintf("NDPluginInventorySetPvSuffix: must be called before iocInit\n");
        return -1;
    }
    publisher()->setSuffix(pvSuffix);
    return 0;
}

static const iocshArg setPvSuffixArg0 = { "pvSuffix", iocshArgString };
static const iocshArg * const setPvSuffixArgs[] = { &setPvSuffixArg0 };
static const iocshFuncDef setPvSuffixFuncDef = { "NDPluginInventorySetPvSuffix", 1, setPvSuffixArgs };
static void setPvSuffixCallFunc(const iocshArgBuf *args)
{
    NDPluginInventorySetPvSuffix(args[0].sval);
}

extern "C" void NDPluginInventoryRegister(void)
{
    // Create the publisher now so its PVA provider exists before startPVAServer/iocInit.
    publisher();
    initHookRegister(inventoryInitHook);
    iocshRegister(&setPvSuffixFuncDef, setPvSuffixCallFunc);
}

extern "C" {
epicsExportRegistrar(NDPluginInventoryRegister);
}
