/*
 * test_NDPluginInventory.cpp
 *
 *  Created on: 15 Sep 2026
 *      Author: Jakub Wlodek
 */
#include <string>
#include <vector>

#include "boost/test/unit_test.hpp"

#include <NDPluginInventory.h>
#include <asynNDArrayDriver.h>
#include <asynDriver.h>

#include "testingutilities.h"
#include "CodecPluginWrapper.h"
#include "HDF5PluginWrapper.h"
#include "ROIPluginWrapper.h"

using namespace std;

struct PluginInventoryTestFixture
{
    asynNDArrayDriver *dummy_driver;
    vector<CodecPluginWrapper*> codecs;
    HDF5PluginWrapper *hdf;
    vector<ROIPluginWrapper*> rois;
    vector<string> codecPorts;
    string hdfPort;
    vector<string> roiPorts;

    /** Create a dummy port driver with two codec, one HDF5 and four ROI plugins.
      * Codec 2 uses a second PV prefix, and the HDF5 plugin is nested under ROI1. */
    PluginInventoryTestFixture()
    {
        string dummy_port("simInvPort");
        uniqueAsynPortName(dummy_port);

        dummy_driver = new asynNDArrayDriver(dummy_port.c_str(), 1, 0, 0,
                asynGenericPointerMask, asynGenericPointerMask, 0, 0, 0, 0);

        // Two codec plugins, each under its own PV prefix.
        for (int i = 0; i < 2; i++) {
            string port("invCodec");
            uniqueAsynPortName(port);
            codecPorts.push_back(port);
            CodecPluginWrapper *codec = new CodecPluginWrapper(port, dummy_port);
            // Plugin type is set in start()
            codec->start();
            // Prefixes are set in writeOctet() when the DevicePrefix/PvPrefix records PINI.
            string device = i == 0 ? "TEST:" : "TEST2:";
            codec->write(NDPluginDriverDevicePrefixString, device);
            codec->write(NDPluginDriverPvPrefixString, device + "Codec1:");
            codecs.push_back(codec);
        }

        // One HDF5 plugin, nested under ROI1.
        hdfPort = "invHDF";
        uniqueAsynPortName(hdfPort);
        hdf = new HDF5PluginWrapper(hdfPort, dummy_port);
        hdf->start();
        hdf->write(NDPluginDriverDevicePrefixString, "TEST:");
        hdf->write(NDPluginDriverPvPrefixString, "TEST:ROI1:HDF1:");

        // Four ROI plugins.
        for (int i = 0; i < 4; i++) {
            string port("invROI");
            uniqueAsynPortName(port);
            roiPorts.push_back(port);
            ROIPluginWrapper *roi = new ROIPluginWrapper(port, dummy_port);
            roi->start();
            roi->write(NDPluginDriverDevicePrefixString, "TEST:");
            roi->write(NDPluginDriverPvPrefixString, "TEST:ROI" + to_string(i + 1) + ":");
            rois.push_back(roi);
        }
    }

    ~PluginInventoryTestFixture()
    {
        for (size_t i = 0; i < codecs.size(); i++) delete codecs[i];
        delete hdf;
        for (size_t i = 0; i < rois.size(); i++) delete rois[i];
        delete dummy_driver;
    }

    // Finds the plugin for a given port within a list of nodes.
    const NDPluginInventory::InventoryNode *findNode(
            const vector<NDPluginInventory::InventoryNode> &nodes,
            const string &portName)
    {
        for (size_t i = 0; i < nodes.size(); i++) {
            if (nodes[i].plugin.portName == portName) return &nodes[i];
        }
        return NULL;
    }

    // Returns the top-level plugins of a given type under a given PV prefix.
    vector<NDPluginInventory::InventoryNode> topLevel(const string &prefix, const string &type)
    {
        NDPluginInventory::Inventory inv = NDPluginInventory::getInventory();
        NDPluginInventory::Inventory::const_iterator treeIt = inv.find(prefix);
        if (treeIt == inv.end()) return vector<NDPluginInventory::InventoryNode>();
        NDPluginInventory::PluginTree::const_iterator typeIt = treeIt->second.find(type);
        if (typeIt == treeIt->second.end()) return vector<NDPluginInventory::InventoryNode>();
        return typeIt->second;
    }
};

BOOST_FIXTURE_TEST_SUITE(PluginInventoryTests, PluginInventoryTestFixture)

// Plugins are grouped by PV prefix, then by plugin type.
BOOST_AUTO_TEST_CASE(test_InventoryKeyedByPrefixAndType)
{
    vector<NDPluginInventory::InventoryNode> codecs1 = topLevel("TEST:", "NDPluginCodec");
    BOOST_REQUIRE_EQUAL(codecs1.size(), 1u);
    BOOST_CHECK_EQUAL(codecs1[0].plugin.portName, codecPorts[0]);
    BOOST_CHECK_EQUAL(codecs1[0].plugin.pvPrefix, "TEST:Codec1:");

    vector<NDPluginInventory::InventoryNode> codecs2 = topLevel("TEST2:", "NDPluginCodec");
    BOOST_REQUIRE_EQUAL(codecs2.size(), 1u);
    BOOST_CHECK_EQUAL(codecs2[0].plugin.portName, codecPorts[1]);

    vector<NDPluginInventory::InventoryNode> rois = topLevel("TEST:", "NDPluginROI");
    BOOST_CHECK_EQUAL(rois.size(), 4u);
    for (size_t i = 0; i < roiPorts.size(); i++) {
        const NDPluginInventory::InventoryNode *n = findNode(rois, roiPorts[i]);
        BOOST_REQUIRE(n != NULL);
        BOOST_CHECK_EQUAL(n->plugin.pvPrefix, "TEST:ROI" + to_string(i + 1) + ":");
    }

    // The HDF5 plugin is nested, so not top-level.
    BOOST_CHECK(topLevel("TEST:", "NDFileHDF5").empty());
}

// A plugin whose PV prefix extends another plugin's PV prefix is nested under it.
BOOST_AUTO_TEST_CASE(test_NestedPlugins)
{
    vector<NDPluginInventory::InventoryNode> rois = topLevel("TEST:", "NDPluginROI");
    const NDPluginInventory::InventoryNode *roi1 = findNode(rois, roiPorts[0]);
    BOOST_REQUIRE(roi1 != NULL);
    BOOST_REQUIRE_EQUAL(roi1->children.size(), 1u);
    BOOST_CHECK_EQUAL(roi1->children[0].plugin.portName, hdfPort);
    BOOST_CHECK_EQUAL(roi1->children[0].plugin.pluginType, "NDFileHDF5");
    BOOST_CHECK_EQUAL(roi1->children[0].plugin.pvPrefix, "TEST:ROI1:HDF1:");

    for (size_t i = 1; i < roiPorts.size(); i++) {
        const NDPluginInventory::InventoryNode *n = findNode(rois, roiPorts[i]);
        BOOST_REQUIRE(n != NULL);
        BOOST_CHECK(n->children.empty());
    }
}

// A plugin is removed from the inventory when it is destroyed.
BOOST_AUTO_TEST_CASE(test_UnregisterOnDelete)
{
    delete rois[3];
    rois[3] = NULL;

    vector<NDPluginInventory::InventoryNode> remaining = topLevel("TEST:", "NDPluginROI");
    BOOST_CHECK_EQUAL(remaining.size(), 3u);
    BOOST_CHECK(findNode(remaining, roiPorts[3]) == NULL);
    BOOST_CHECK(findNode(remaining, roiPorts[0]) != NULL);
}

// Removing a parent moves its children to the top level.
BOOST_AUTO_TEST_CASE(test_ChildPromotedWhenParentDeleted)
{
    delete rois[0];
    rois[0] = NULL;

    vector<NDPluginInventory::InventoryNode> hdfs = topLevel("TEST:", "NDFileHDF5");
    BOOST_REQUIRE_EQUAL(hdfs.size(), 1u);
    BOOST_CHECK_EQUAL(hdfs[0].plugin.portName, hdfPort);
}

BOOST_AUTO_TEST_SUITE_END()
