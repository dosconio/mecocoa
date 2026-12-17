#ifndef DEVSMAN_GPU_HPP_
#define DEVSMAN_GPU_HPP_

namespace uni {
	class GraphicProcessInterface;
	class VideoDevice;
}

struct DeviceGraphicProcessRuntime;
struct DeviceNode;

#include "taskman.hpp"

// The node owns this record; the processing backend remains driver-owned.
struct DeviceGraphicProcessRuntime {
	uni::GraphicProcessInterface& process;
	Mutex mutex;

	explicit DeviceGraphicProcessRuntime(uni::GraphicProcessInterface& backend);
};

// Device management owns the record; the screen and processing device nodes are borrowed.
struct DeviceScreenGraphicBinding {
	const uni::VideoDevice* screen = nullptr;
	uni::Vector<DeviceNode*> processors;
	DeviceScreenGraphicBinding* next = nullptr;
};

#endif
