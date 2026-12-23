package boxedwine.org.writers;

import boxedwine.org.data.*;
import boxedwine.org.marshal.VkHostMarshal;
import boxedwine.org.marshal.VkHostMarshalType;

import java.io.FileOutputStream;
import java.util.HashSet;
import java.util.Hashtable;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Vector;

/**
 * Created by James on 8/21/2021.
 */
public class VkHost {
    private static String objectType(VkType type) {
        while (type != null) {
            if (type.objtypeenum != null) return type.objtypeenum;
            type = type.parent;
        }
        return null;
    }

    private static boolean destroysObject(VkFunction fn) {
        if (!fn.name.startsWith("vkDestroy") || fn.params.size() != 3) return false;
        return fn.params.get(1).paramType.getType().equals("VK_DEFINE_NON_DISPATCHABLE_HANDLE")
                && fn.params.get(2).paramType.name.equals("VkAllocationCallbacks")
                && (fn.params.get(0).paramType.name.equals("VkDevice") || fn.params.get(0).paramType.name.equals("VkInstance"));
    }

    private static boolean createsObject(VkData data, VkFunction fn, VkParam param) {
        if (!(fn.name.startsWith("vkCreate") || fn.name.equals("vkRegisterDeviceEventEXT") || fn.name.equals("vkRegisterDisplayEventEXT"))) return false;
        if (!param.isPointer || param.isConst || !param.paramType.getType().equals("VK_DEFINE_NON_DISPATCHABLE_HANDLE")) return false;
        String type = objectType(param.paramType);
        for (VkFunction candidate : data.functions)
            if (destroysObject(candidate) && type != null && type.equals(objectType(candidate.params.get(1).paramType))) return true;
        return false;
    }

    private static String objectCount(VkParam param) {
        if (param.len == null) return "1";
        return (param.countParam.isPointer && !param.countInStructure ? "*" : "") + param.len;
    }

    private static void prepareCreatedObjects(VkData data, VkFunction fn, StringBuilder out) {
        for (VkParam param : fn.params) {
            if (!createsObject(data, fn, param)) continue;
            // Pipeline/shader array creation may return both live handles and an
            // error. Start all slots empty so cleanup never records input poison.
            out.append("    if (" + param.name + ") for (U32 i=0;i<(U32)(" + objectCount(param) + ");++i) " + param.name + "[i] = VK_NULL_HANDLE;\n");
        }
        if (fn.name.equals("vkCreatePipelineBinariesKHR")) {
            out.append("    const U32 binaryCapacity = pBinaries.s.pipelineBinaryCount;\n");
            out.append("    if (pBinaries.s.pPipelineBinaries) for (U32 i=0;i<binaryCapacity;++i) pBinaries.s.pPipelineBinaries[i] = VK_NULL_HANDLE;\n");
        }
    }

    private static void recordCreatedObjects(VkData data, VkFunction fn, StringBuilder out) {
        if (destroysObject(fn)) {
            VkParam param = fn.params.get(1);
            out.append("    forgetVulkanObject(pBoxedInfo, " + objectType(param.paramType) + ", (U64)" + param.name + ");\n");
        }
        for (VkParam param : fn.params) {
            if (!createsObject(data, fn, param)) continue;
            boolean partial = param.paramType.name.equals("VkPipeline") || param.paramType.name.equals("VkShaderEXT");
            out.append("    if (" + (partial ? "" : "EAX == VK_SUCCESS && ") + param.name + ")\n");
            out.append("        for (U32 i=0;i<(U32)(" + objectCount(param) + ");++i) trackVulkanObject(pBoxedInfo, "
                    + objectType(param.paramType) + ", (U64)" + param.name + "[i]);\n");
        }
        if (fn.name.equals("vkCreatePipelineBinariesKHR")) {
            out.append("    if (pBinaries.s.pPipelineBinaries) for (U32 i=0;i<std::min(binaryCapacity, pBinaries.s.pipelineBinaryCount);++i)\n");
            out.append("        trackVulkanObject(pBoxedInfo, VK_OBJECT_TYPE_PIPELINE_BINARY_KHR, (U64)pBinaries.s.pPipelineBinaries[i]);\n");
        }
    }

    private static void writeObjectCleanup(VkData data, StringBuilder out) {
        Map<String, Vector<VkFunction>> destructors = new LinkedHashMap<>();
        for (VkFunction fn : data.functions) {
            if (destroysObject(fn)) destructors.computeIfAbsent(objectType(fn.params.get(1).paramType), key -> new Vector<>()).add(fn);
        }
        out.append("void destroyTrackedVulkanObject(BoxedVulkanInfo* info, VkObjectType type, U64 handle) {\n    switch (type) {\n");
        for (Map.Entry<String, Vector<VkFunction>> entry : destructors.entrySet()) {
            out.append("    case " + entry.getKey() + ":\n");
            for (VkFunction fn : entry.getValue()) {
                String owner = fn.params.get(0).paramType.name.equals("VkDevice") ? "device" : "instance";
                out.append("        if (info->p" + fn.name + ") { info->p" + fn.name + "(info->" + owner + ", ("
                        + fn.params.get(1).paramType.name + ")handle, nullptr); return; }\n");
            }
            out.append("        break;\n");
        }
        out.append("    default: break;\n    }\n    kpanic_fmt(\"Missing Vulkan object destructor: %u\", (U32)type);\n}\n\n");
    }

    static public void write(VkData data, String dir) throws Exception {
        FileOutputStream fosPassThrough = new FileOutputStream(dir+"vk_host.cpp");
        FileOutputStream fosMarshal = new FileOutputStream(dir+"vk_host_marshal.cpp");
        FileOutputStream fosMarshalHeader = new FileOutputStream(dir+"vk_host_marshal.h");
        write(data, fosPassThrough, fosMarshal, fosMarshalHeader);
        fosPassThrough.close();
        fosMarshal.close();
        fosMarshalHeader.close();

        fosPassThrough = new FileOutputStream(dir+"vk_host.h");
        writeHeader(data, fosPassThrough, data.functions);
        fosPassThrough.close();
    }

    static private void hostCall(VkFunction fn, StringBuilder out) throws Exception {
        if (fn.name.equals("vkCreateDebugReportCallbackEXT")) {
            out.append("    pBoxedInfo->debugReportCallbacks[(U64)tmp_pCallback] = (MarshalCallbackData*)local_pCreateInfo.s.pUserData;\n");
        } else if (fn.name.equals("vkDestroyDebugReportCallbackEXT")) {
            out.append("    delete pBoxedInfo->debugReportCallbacks[(U64)callback];\n");
            out.append("    pBoxedInfo->debugReportCallbacks.erase((U64)callback);\n");
        } else if (fn.name.equals("vkCreateDebugUtilsMessengerEXT")) {
            out.append("    pBoxedInfo->debugUtilsCallbacks[(U64)tmp_pMessenger] = (MarshalCallbackData*)local_pCreateInfo.s.pUserData;\n");
        } else if (fn.name.equals("vkDestroyDebugUtilsMessengerEXT")) {
            out.append("    delete pBoxedInfo->debugUtilsCallbacks[(U64)messenger];\n");
            out.append("    pBoxedInfo->debugUtilsCallbacks.erase((U64)messenger);\n");
        }
        String pfn = "";
        if (fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
            pfn += "pBoxedInfo->";
        }
        pfn += "p";
        pfn += fn.name;
        out.append("    ");
        if (fn.returnType.sizeof == 0) {
            out.append(pfn);
        } else if (fn.returnType.sizeof == 4) {
            out.append("EAX = (U32)");;
            out.append(pfn);
        } else if (fn.returnType.sizeof == 8) {
            out.append(fn.returnType.name);
            out.append(" result = ");
            out.append(pfn);
        } else {
            throw new Exception("Unhandled call return size: " + fn.returnType.sizeof);
        }
        boolean first = true;
        out.append("(");
        for (VkParam param : fn.params) {
            if (!first) {
                out.append(", ");
            }
            first = false;
            out.append(param.nameInFunction);
        }
        out.append(");\n");
        if (fn.returnType.sizeof == 8) {
            out.append("    EAX = (U32)result;\n");
            out.append("    EDX = (U32)(result >> 32);\n");
        }
    }

    static private void setCountParam(VkFunction fn, VkParam param) {
        if (param.len != null) {
            for (VkParam p : fn.params) {
                if (p.name.equals(param.len)) {
                    param.countParam = p;
                    return;
                }
                if (param.len.startsWith(p.name + "->")) {
                    param.countParam = p;
                    param.countInStructure = true;
                    return;
                }
            }
        }
    }

    static private void writeFunction(VkData data, VkFunction fn, StringBuilder out) throws Exception {
        int stackPos = 1;

        // start of function
        if (fn.returnType.sizeof != 0) {
            out.append("// return type: "+fn.returnType.name+"("+fn.returnType.sizeof+" bytes)\n");
        }
        out.append("void vk_" + fn.name.substring(2) + "(CPU* cpu) {\n");
        if (!fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
            out.append("    if (!initVulkan()) { EAX = VK_ERROR_INITIALIZATION_FAILED; return; }\n");
        }/*
        out.append("    klog(\"");
        out.append(fn.name);
        out.append("\");\n");
        */

        Hashtable<String, VkHostMarshal> paramMarshals = new Hashtable<>();

        // marshal data if needed from emulated 32-bit linux to host system

        // find if a stride references another param
        VkParam strideParam = null;
        for (VkParam param : fn.params) {
            if (param.stride == null) {
                continue;
            }
            for (VkParam p : fn.params) {
                if (p.name.equals(param.stride)) {
                    strideParam = p;
                    break;
                }
            }
        }
        // if a stride does reference another param, lets write that param first so the param that uses the stride can use it
        for (VkParam param : fn.params) {
            if (param != strideParam) {
                stackPos += param.getStackWords();
                continue;
            }
            param.nameInFunction = param.name;
            param.paramArg = (param.getStackWords() == 2 ? "QARG" : "ARG") + stackPos;
            if (param.isPointer) {
                setCountParam(fn, param);
            }
            VkHostMarshal marshal = VkHostMarshalType.getMarshal(fn, param);
            paramMarshals.put(param.paramArg , marshal);
            marshal.before(data, fn, out, param);
            if (stackPos == 1 && fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
                out.append("    BoxedVulkanInfo* pBoxedInfo = getInfoFromHandle(cpu->memory, ARG1);\n");
            }
            stackPos += param.getStackWords();
        }
        stackPos = 1;
        for (VkParam param : fn.params) {
            if (param == strideParam) {
                stackPos += param.getStackWords();
                continue;
            }
            param.nameInFunction = param.name;
            param.paramArg = (param.getStackWords() == 2 ? "QARG" : "ARG") + stackPos;
            if (param.isPointer) {
                setCountParam(fn, param);
            }
            VkHostMarshal marshal = VkHostMarshalType.getMarshal(fn, param);
            paramMarshals.put(param.paramArg , marshal);
            marshal.before(data, fn, out, param);
            if (stackPos == 1 && fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
                out.append("    BoxedVulkanInfo* pBoxedInfo = getInfoFromHandle(cpu->memory, ARG1);\n");
            }
            stackPos += param.getStackWords();
        }
        // make actual vulkan call on host
        if (fn.name.equals("vkCreateDescriptorUpdateTemplate") || fn.name.equals("vkCreateDescriptorUpdateTemplateKHR")) {
            out.append("    std::vector<VkDescriptorUpdateTemplateEntry> hostEntries;\n");
            out.append("    VkDescriptorUpdateTemplateCreateInfo hostCreateInfo = *pCreateInfo;\n");
            out.append("    if (!prepareDescriptorTemplate(hostCreateInfo, hostEntries)) { EAX = VK_ERROR_FEATURE_NOT_PRESENT; return; }\n");
            out.append("    pCreateInfo = &hostCreateInfo;\n");
        }
        prepareCreatedObjects(data, fn, out);
        hostCall(fn, out);
        recordCreatedObjects(data, fn, out);
        if (fn.name.equals("vkDestroyCommandPool"))
            out.append("    releaseVulkanCommandPool(pBoxedInfo, cpu->memory, commandPool);\n");
        // marshal data if needed from host system back to emulated 32-bit linux
        VkCopyData copyData = data.copyData.get(fn.name);
        for (VkParam param : fn.params) {
            paramMarshals.get(param.paramArg).after(data, fn, out, param);
            if (copyData != null && copyData.destroyFunction.equals(fn.name) && copyData.destroyParamName.equals(param.name)) {
                out.append("    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pBoxedInfo->cacheMutex);\n");
                out.append("    pBoxedInfo->");
                out.append(copyData.variableName);
                out.append(".erase((U64)");
                out.append(copyData.destroyKey);
                out.append(");\n");
            }
        }
        out.append("}\n");
    }

    static private void writeHeader(VkData data, FileOutputStream fos, Vector<VkFunction> hostFunctions) throws Exception {
        StringBuilder out = new StringBuilder();
        out.append("#ifndef __VK_HOST__H__\n");
        out.append("#define __VK_HOST__H__\n");
        out.append("#include <unordered_set>\n");
        out.append("#include <set>\n");
        out.append("#define VK_NO_PROTOTYPES\n");
        out.append("#include \"vk/vulkan.h\"\n");
        out.append("#include \"vk/vulkan_core.h\"\n");
        out.append("#ifndef BOXED_VK_EXTERN\n");
        out.append("#define BOXED_VK_EXTERN extern\n");
        out.append("#endif\n");
        HashSet<String> forwardedClass = new HashSet<>();
        for (VkCopyData copyData : data.copyData.values()) {
            if (!forwardedClass.contains(copyData.marshalType)) {
                forwardedClass.add(copyData.marshalType);
                out.append("class ");
                out.append(copyData.marshalType);
                out.append(";\n");
            }
        }
        out.append("class BoxedVulkanInfo;\n");
        out.append("class MarshalCallbackData;\n");
        out.append("void trackVulkanObject(BoxedVulkanInfo* info, VkObjectType type, U64 handle);\n");
        out.append("void forgetVulkanObject(BoxedVulkanInfo* info, VkObjectType type, U64 handle);\n");
        out.append("void destroyTrackedVulkanObject(BoxedVulkanInfo* info, VkObjectType type, U64 handle);\n");
        out.append("void cleanupVulkanObjects(BoxedVulkanInfo* info);\n");
        out.append("VkBaseOutStructure* vulkanGetNextPtr(BoxedVulkanInfo* pBoxedInfo, KMemory* memory, U32 address);\n");
        out.append("void vulkanDeleteNextPtr(const void* pNext);\n");
        out.append("U32 createVulkanPtr(KMemory* memory, void* value, BoxedVulkanInfo* info);\n");
        out.append("BoxedVulkanInfo* createVulkanDeviceInfo(VkDevice device, BoxedVulkanInfo* instanceInfo);\n");
        out.append("void vulkanWriteNextPtr(BoxedVulkanInfo* pBoxedInfo, KMemory* memory, U32 address, const void* pNext);\n");
        out.append("void* getVulkanPtr(KMemory* memory, U32 address);\n");
        for (VkFunction fn : hostFunctions ) {
            if (!fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
                out.append("BOXED_VK_EXTERN PFN_");
                out.append(fn.name);
                out.append(" p");
                out.append(fn.name);
                out.append(";\n");
            }
        }
        for (VkFunction fn : hostFunctions ) {
            out.append("void vk_");
            out.append(fn.name.substring(2));
            out.append("(CPU* cpu);\n");
        }
        out.append("U64 translateVulkanObjectHandle(KMemory* memory, VkObjectType type, U64 handle);\n");
        out.append("bool prepareDescriptorTemplate(VkDescriptorUpdateTemplateCreateInfo& info, std::vector<VkDescriptorUpdateTemplateEntry>& entries);\n");
        out.append("const void* marshalDescriptorTemplateData(BoxedVulkanInfo* info, KMemory* memory, VkDescriptorUpdateTemplate descriptorTemplate, U32 address, std::vector<U8>& storage);\n");
        out.append("struct VulkanMemoryAllocation { U64 size = 0; U32 mappedAddress = 0; U32 mappedLen = 0; };\n");
        out.append("void registerVkMemoryAllocation(BoxedVulkanInfo* info, VkDeviceMemory memory, VkDeviceSize size);\n");
        out.append("void unregisterVkMemoryAllocation(BoxedVulkanInfo* info, VkDeviceMemory memory);\n");
        out.append("U32 mapVkMemory(BoxedVulkanInfo* info, VkDeviceMemory memory, void* pData, VkDeviceSize offset, VkDeviceSize len);\n");
        out.append("void unmapVkMemory(BoxedVulkanInfo* info, VkDeviceMemory memory);\n");
        out.append("void cacheDescriptorTemplate(BoxedVulkanInfo* info, U64 handle, const VkDescriptorUpdateTemplateCreateInfo& source);\n");
        out.append("void cacheImageInfo(BoxedVulkanInfo* info, U64 handle, const VkImageCreateInfo& source);\n");
        out.append("void registerVulkanCommandBuffer(BoxedVulkanInfo* info, VkCommandPool pool, U32 wrapper);\n");
        out.append("void releaseVulkanCommandBuffer(BoxedVulkanInfo* info, KMemory* memory, VkCommandPool pool, U32 wrapper);\n");
        out.append("void releaseVulkanCommandPool(BoxedVulkanInfo* info, KMemory* memory, VkCommandPool pool);\n");
        out.append("class BoxedVulkanInfo {\npublic:\n");
        out.append("    VkInstance instance = VK_NULL_HANDLE;\n");
        out.append("    VkDevice device = VK_NULL_HANDLE;\n");
        out.append("    PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;\n");
        out.append("    bool xlibSurfaceEnabled = false;\n");
        out.append("    BOXEDWINE_MUTEX memoryMutex;\n");
        out.append("    std::unordered_map<U64, VulkanMemoryAllocation> allocations;\n");
        out.append("    BOXEDWINE_MUTEX cacheMutex;\n");
        out.append("    BOXEDWINE_MUTEX objectMutex;\n");
        out.append("    std::set<std::pair<VkObjectType, U64>> liveObjects;\n");
        out.append("    std::unordered_map<U64, std::unordered_set<U32>> commandBuffersByPool;\n");
        for (VkFunction fn : hostFunctions ) {
            if (data.manuallyHandledFunctions.contains(fn.name)) {
                continue;
            }
            if (fn.params.elementAt(0).paramType.getType().equals("VK_DEFINE_HANDLE")) {
                out.append("    PFN_");
                out.append(fn.name);
                out.append(" p");
                out.append(fn.name);
                out.append(" = nullptr;\n");
            }
        }
        out.append("    std::unordered_map<BString, U32> functionAddressByName;\n");
        out.append("    std::unordered_map<U32, void*> rayTracingCaptureReplayShaderGroupHandles;\n");
        out.append("    std::unordered_map<U64, MarshalCallbackData*> debugReportCallbacks;\n");
        out.append("    std::unordered_map<U64, MarshalCallbackData*> debugUtilsCallbacks;\n");
        HashSet<String> done = new HashSet<>();
        for (VkCopyData copyData : data.copyData.values()) {
            if (done.contains(copyData.variableName)) {
                continue;
            }
            done.add(copyData.variableName);
            out.append("    std::unordered_map<U64, std::shared_ptr<");
            out.append(copyData.marshalType);
            out.append(">> ");
            out.append(copyData.variableName);
            out.append(";\n");
        }
        out.append("    VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;\n");
        out.append("};\n");

        out.append("#endif\n");
        fos.write(out.toString().getBytes());
    }

    static public void write(VkData data, FileOutputStream fos, FileOutputStream fosMarshal, FileOutputStream fosMarshalHeader) throws Exception {
        StringBuilder out = new StringBuilder();
        out.append("// DON'T MODIFY, this is autogenerated\n");
        out.append("#include \"boxedwine.h\"\n");
        out.append("#ifdef BOXEDWINE_VULKAN\n");
        out.append("#include <SDL3/SDL.h>\n");
        out.append("#include <SDL3/SDL_vulkan.h>\n");
        out.append("#define VK_NO_PROTOTYPES\n");
        out.append("#include \"vk/vulkan.h\"\n");
        out.append("#include \"vk/vulkan_core.h\"\n");
        out.append("#define BOXED_VK_EXTERN\n");
        out.append("#include \"vk_host.h\"\n");
        out.append("#include \"vk_host_marshal.h\"\n\n");
        out.append("bool initVulkan();\n");
        out.append("BoxedVulkanInfo* getInfoFromHandle(KMemory* memory, U32 address);\n");
        out.append("void freeVulkanPtr(KMemory* memory, U32 p);\n");
        for (int i=0;i<26;i++) {
            out.append("#define ARG");
            out.append(i+1);
            out.append(" cpu->peek32(");
            out.append(i+1);
            out.append(")\n");
            out.append("#define QARG" + (i+1) + " ((U64)cpu->peek32(" + (i+1)
                    + ") | ((U64)cpu->peek32(" + (i+2) + ") << 32))\n");
        }
        StringBuilder part2 = new StringBuilder();
        writeObjectCleanup(data, part2);

        for (VkFunction fn : data.functions ) {
            if (data.manuallyHandledFunctions.contains(fn.name)) {
                continue;
            }
            writeFunction(data, fn, part2);
        }

        StringBuilder tmp = new StringBuilder();

        Hashtable<String, String> structTypes = new Hashtable<>();
        for (VkType t : data.types.values()) {
            if (t.structType != null && t.structType.equals("VK_STRUCTURE_TYPE_FAULT_DATA")) {
                int ii=0;
            }
             if (t.structType != null && data.orderedTypes.contains(t) && !data.ignoreStructTypes.contains(t.structType)) {
                 structTypes.put(t.structType, t.name);
                 t.needMarshalOut = true;
                 t.setNeedMarshalIn(data, true);
             }
        }
        for (String ext : structTypes.values()) {
            VkType extType = data.types.get(ext);
            if (extType != null) {
                extType.setNeedMarshalIn(data, true);
                extType.needMarshalOut = true;
            }
        }
        // pass 1 will add more types that need marshaling, like VkApplicationInfo
        for (int i=0;i<3;i++) {
            Hashtable<String, VkType> types = (Hashtable)data.types.clone();
            for (VkType t : types.values()) {
                if (t.isNeedMarshalIn() || t.needMarshalOut) {
                    VkHostMarshalType.write(data, t, tmp);
                }
            }
        }

        // pass 4
        StringBuilder outMarshal = new StringBuilder();
        StringBuilder outHeader = new StringBuilder();

        // vk_host_marshal.cpp
        outMarshal.append("// DON'T MODIFY, this is autogenerated\n");
        outMarshal.append("#include \"boxedwine.h\"\n");
        outMarshal.append("#ifdef BOXEDWINE_VULKAN\n");
        outMarshal.append("#include <SDL3/SDL.h>\n");
        outMarshal.append("#include <SDL3/SDL_vulkan.h>\n");
        outMarshal.append("#define VK_NO_PROTOTYPES\n");
        outMarshal.append("#include \"vk/vulkan.h\"\n");
        outMarshal.append("#include \"vk/vulkan_core.h\"\n");
        outMarshal.append("#include \"vk_host.h\"\n\n");
        outMarshal.append("#include \"vk_host_marshal.h\"\n");
        outMarshal.append("#include \"vk_format_utils.h\"\n\n");

        outHeader.append("struct MarshalFloat {\n");
        outHeader.append("    union {\n");
        outHeader.append("        float f;\n");
        outHeader.append("        U32   i;\n");
        outHeader.append("    };\n");
        outHeader.append("};\n");

        outHeader.append("class MarshalCallbackData {\n");
        outHeader.append("public:\n");
        outHeader.append("    U32 callbackAddress;\n");
        outHeader.append("    U32 userData;\n");
        outHeader.append("};\n");
        outHeader.append("VkBool32 VKAPI_PTR boxed_vkDebugReportCallbackEXT(VkDebugReportFlagsEXT flags, VkDebugReportObjectTypeEXT objectType, uint64_t object, size_t location, int32_t messageCode, const char* pLayerPrefix, const char* pMessage, void* pUserData);\n");
        outHeader.append("VkBool32 VKAPI_PTR boxed_vkDebugUtilsMessengerCallbackEXT(VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity, VkDebugUtilsMessageTypeFlagsEXT messageTypes, const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData, void* pUserData);\n");
        for (VkType t : data.orderedTypes) {
            if (t.isNeedMarshalIn() || t.needMarshalOut) {
                VkHostMarshalType.write(data, t, outMarshal);
                VkHostMarshalType.writeHeader(t, outHeader);
            }
        }
        outMarshal.append("#endif\n\n");
        fosMarshal.write(outMarshal.toString().getBytes());
        fosMarshalHeader.write(outHeader.toString().getBytes());

        part2.append("VkBaseOutStructure* vulkanGetNextPtr(BoxedVulkanInfo* pBoxedInfo, KMemory* memory, U32 address) {\n");
        part2.append("    if (address == 0) {\n");
        part2.append("        return NULL;\n");
        part2.append("    }\n");
        part2.append("    VkStructureType type = (VkStructureType)memory->readd(address);\n");
        part2.append("    switch (type) {\n");
        for (String key : structTypes.keySet()) {
            part2.append("        case ");
            part2.append(key);
            part2.append(": {\n");
            part2.append("            ");
            part2.append(structTypes.get(key));
            part2.append("* p = new ");
            part2.append(structTypes.get(key));
            part2.append("();\n");
            part2.append("            Marshal");
            part2.append(structTypes.get(key));
            part2.append("::read(pBoxedInfo, memory, address, p);\n");
            part2.append("            return (VkBaseOutStructure*)p;\n");
            part2.append("        }\n");
        }
        part2.append("       default:\n");
        part2.append("            kpanic_fmt(\"vulkanGetNextPtr not implemented for %d\", type);\n");
        part2.append("            return nullptr;\n");
        part2.append("    }\n");
        part2.append("}\n");

        part2.append("void vulkanDeleteNextPtr(const void* p) {\n");
        part2.append("    if (!p) return;\n");
        part2.append("    VkBaseOutStructure* pNext = (VkBaseOutStructure*)p;\n");
        part2.append("    if (pNext->pNext) vulkanDeleteNextPtr(pNext->pNext);\n");
        part2.append("    switch (pNext->sType) {\n");
        for (String key : structTypes.keySet()) {
            part2.append("        case ");
            part2.append(key);
            part2.append(":\n");
            part2.append("            ");
            part2.append("delete (");
            part2.append(structTypes.get(key));
            part2.append("*)pNext;\n");
            part2.append("            break;\n");
        }
        part2.append("       default:\n");
        part2.append("            kpanic_fmt(\"vulkanGetNextPtr not implemented for %d\", pNext->sType);\n");
        part2.append("    }\n");
        part2.append("}\n");

        part2.append("void vulkanWriteNextPtr(BoxedVulkanInfo* pBoxedInfo, KMemory* memory, U32 address, const void* p) {\n");
        part2.append("    if (address == 0) {\n");
        part2.append("        return;\n");
        part2.append("    }\n");
        part2.append("    VkStructureType type = (VkStructureType)memory->readd(address);\n");
        part2.append("    switch (type) {\n");
        for (String key : structTypes.keySet()) {
            part2.append("        case ");
            part2.append(key);
            part2.append(": {\n");
            part2.append("            Marshal");
            part2.append(structTypes.get(key));
            part2.append("::write(pBoxedInfo, memory, address, (");
            part2.append(structTypes.get(key));
            part2.append("*)p);\n");
            part2.append("            break;\n");
            part2.append("        }\n");
        }
        part2.append("       default:\n");
        part2.append("            kpanic_fmt(\"vulkanWriteNextPtr not implemented for %d\", type);\n");
        part2.append("    }\n");
        part2.append("}\n");

        out.append("#if defined(__linux__) && defined(__i386__)\n");
        for (VkType t : data.orderedTypes) {
            if (!t.isNeedMarshalIn() && !t.needMarshalOut) {
                continue;
            }
            out.append("static_assert(sizeof(");
            out.append(t.name);
            out.append(") == ");
            out.append(t.sizeof);
            out.append(", \"false\");\n");
        }
        out.append("#endif\n\n");

        part2.append("#endif\n\n");
        fos.write(out.toString().getBytes());
        fos.write(part2.toString().getBytes());
    }
}
