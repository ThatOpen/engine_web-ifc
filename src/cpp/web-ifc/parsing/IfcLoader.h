/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#pragma once

#include <map>
#include <string>
#include <vector>
#include <unordered_map>
#include <istream>
#include <set>
#include <cstdint>
#include <string_view>

#include "IfcTokenStream.h"
#include "../schema/IfcSchemaManager.h"
#include <ankerl/unordered_dense.h>

namespace webifc::parsing
{
  
	class IfcLoader {
  
    public:
      IfcLoader(uint32_t tapeSize, uint64_t memoryLimit,uint32_t lineWriterBuffer, const schema::IfcSchemaManager &schemaManager);  
      ~IfcLoader();
      const std::vector<uint32_t> GetHeaderLinesWithType(const uint32_t type) const;
      bool LoadFile(const std::function<uint32_t(char *, size_t, size_t)> &requestData);
      bool LoadFile(std::istream &requestData);
      void SaveFile(const std::function<void(char *, size_t)> &outputData, bool orderLinesByExpressID) const;
      void SaveFile(std::ostream &outputData, bool orderLinesByExpressID) const;
      // The text of a line as in a saved file, up to and including the closing ';', with the text of some of its arguments
      // replaced, by their position
      std::string GetLineAsText(const uint32_t expressID, const std::map<uint32_t, std::string> &replacements = {}) const;
      const std::vector<uint32_t> GetExpressIDsWithType(const uint32_t type) const;
      uint32_t GetMaxExpressId() const;
      bool IsValidExpressID(const uint32_t expressID) const;
      uint32_t GetLineType(const uint32_t expressID) const;
      bool IsAtEnd() const;
      void MoveToLineArgument(const uint32_t expressID, const uint32_t argumentIndex) const;
      void MoveToHeaderLineArgument(const uint32_t lineID, const uint32_t argumentIndex) const;
      std::string_view GetStringArgument() const;
      std::string_view GetBinaryArgument() const;
      std::string GetDecodedStringArgument() const;
      std::string GetExpandedUUIDArgument() const;
      double GetDoubleArgument() const;
      int64_t GetIntArgument() const;
      int64_t GetIntArgument(const uint32_t tapeOffset) const;
      double GetDoubleArgument(const uint32_t tapeOffset) const;
      std::string_view  GetDoubleArgumentAsString() const;
      double GetOptionalDoubleParam(double defaultValue) const;
      uint32_t GetRefArgument() const;
      uint32_t GetRefArgument(const uint32_t tapeOffset) const;
      uint32_t GetOptionalRefArgument() const;
      IfcTokenType GetTokenType() const;
      IfcTokenType GetTokenType(const uint32_t tapeOffset) const;
      const std::vector<uint32_t> GetSetArgument() const;
      std::vector<uint32_t> GetAllLines() const;
      const std::vector<std::vector<uint32_t>> GetSetListArgument() const;
      void MoveToArgumentOffset(const uint32_t expressID, const uint32_t argumentIndex) const;
      uint32_t GetNoLineArguments(uint32_t expressID) const;
      void StepBack() const;
      IFC_SCHEMA GetSchema() const;
      void Push(void *v, const uint64_t size);
      uint64_t GetTotalSize() const;
      void UpdateLineTape(const uint32_t expressID, const uint32_t type, const uint32_t start);
      void AddHeaderLineTape(const uint32_t type, const uint32_t start);
      uint32_t GetCurrentLineExpressID() const;
      void RemoveLine(const uint32_t expressID);
      uint64_t GetRevision() const { return _revision; }
      void PushDouble(double input);
      void PushInt(int64_t input);
      std::string GenerateUUID() const;
      IfcLoader* Clone();
      uint32_t GetNextExpressID(uint32_t expressId) const;
      template <typename T> void Push(T input)
      {
        _tokenStream->Push(input);
      }

    private:
      struct IfcLine 
      {
        uint32_t ifcType;
        uint32_t tapeOffset;
      };
      IfcLoader(uint32_t maxExpressId, uint32_t lineWriterBuffer, const schema::IfcSchemaManager &schemaManager, IfcTokenStream * tokenStream, ankerl::unordered_dense::map<uint32_t, IfcLine> &lines, std::vector<IfcLine> &headerLines,std::unordered_map<uint32_t, std::vector<uint32_t>> &ifcTypeToExpressID);
      uint64_t _revision = 0;
      uint32_t _maxExpressId;
      const uint32_t _lineWriterBuffer;
      const schema::IfcSchemaManager &_schemaManager;
      IfcTokenStream * _tokenStream;
      ankerl::unordered_dense::map<uint32_t, IfcLine> _lines;
      std::vector<IfcLine> _headerLines;
      std::unordered_map<uint32_t, std::vector<uint32_t>> _ifcTypeToExpressID;
      void ParseLines();
      void WriteLine(const IfcLine &line, std::ostream &output, const std::map<uint32_t, std::string> &replacements = {}) const;
      void ArgumentOffset(const uint32_t argumentIndex) const;      
      
	};
}
