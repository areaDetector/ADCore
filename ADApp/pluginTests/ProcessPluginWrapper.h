/*
 * ProcessPluginWrapper.h
 *
 *  Created on: 18 Dec 2026
 *      Author: Jakub Wlodek
 */

#ifndef ADAPP_PLUGINTESTS_PROCESSPLUGINWRAPPER_H_
#define ADAPP_PLUGINTESTS_PROCESSPLUGINWRAPPER_H_

#include <NDPluginProcess.h>
#include "AsynPortClientContainer.h"

class ProcessPluginWrapper : public NDPluginProcess, public AsynPortClientContainer
{
public:
  ProcessPluginWrapper(const std::string& port, const std::string& detectorPort);
  virtual ~ProcessPluginWrapper();
};

#endif /* ADAPP_PLUGINTESTS_PROCESSPLUGINWRAPPER_H_ */
