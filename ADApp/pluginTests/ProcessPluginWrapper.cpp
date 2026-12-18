/*
 * ProcessPluginWrapper.cpp
 *
 *  Created on: 18 Dec 2026
 *      Author: Jakub Wlodek
 */

#include "ProcessPluginWrapper.h"

ProcessPluginWrapper::ProcessPluginWrapper(const std::string& port, const std::string& detectorPort)
  :  NDPluginProcess(port.c_str(), 50, 1, detectorPort.c_str(), 0, 0, 0, 0, 0),
     AsynPortClientContainer(port)
{
}

ProcessPluginWrapper::~ProcessPluginWrapper()
{
  cleanup();
}
