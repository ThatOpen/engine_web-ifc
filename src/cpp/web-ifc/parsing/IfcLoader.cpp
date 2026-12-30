/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
 
#include <sstream>
#include <string>
#include <cmath>
#include <algorithm>
#include <format>
#include <optional>
#include <fast_float/fast_float.h>
#include <spdlog/spdlog.h>
#include "IfcLoader.h"
#include "../../version.h"
#include "../schema/IfcSchemaManager.h" 

namespace webifc::parsing {

  void p21encode(std::string_view input, std::ostringstream &output);
  std::string p21decode(std::string_view & str);
  std::string generateStringUUID();
  std::string expandIfcGuid(const std::string_view &guid);
  std::string compressIfcGuid(const std::string& guid);
 
   IfcLoader::IfcLoader(uint32_t tapeSize, uint64_t memoryLimit,uint32_t lineWriterBuffer, const schema::IfcSchemaManager &schemaManager) :_lineWriterBuffer(lineWriterBuffer), _schemaManager(schemaManager)
   { 
     uint64_t maxChunks;
     if (memoryLimit > 0) maxChunks = memoryLimit/tapeSize; 
     else maxChunks = 0;
     _tokenStream = new IfcTokenStream(tapeSize,maxChunks);
     _maxExpressId=0;
   }  
   
   const std::vector<uint32_t> IfcLoader::GetExpressIDsWithType(const uint32_t type) const
   { 
      if (_ifcTypeToExpressID.count(type)==0) return {};
      return _ifcTypeToExpressID.at(type);
   }
   
   const std::vector<uint32_t> IfcLoader::GetHeaderLinesWithType(const uint32_t type) const
   { 
     std::vector<uint32_t> ret;
     for (size_t i=0; i < _headerLines.size();i++)
     {
        if (_headerLines[i].ifcType==type) ret.push_back(i);
     }
     return ret;
   }
   
   bool IfcLoader::LoadFile(const std::function<uint32_t(char *, size_t, size_t)> &requestData)
   { 
     if (!_tokenStream->SetTokenSource(requestData)) return false;
     ParseLines();
     return true;
   }

IFC_SCHEMA IfcLoader::GetSchema() const
{ 
   auto lines = GetHeaderLinesWithType(schema::FILE_SCHEMA);
   if (lines.empty()) return IFC2X3;
   MoveToHeaderLineArgument(lines[0], 0);
   const auto& maps = _schemaManager.GetAvailableSchemaMaps();
   for (uint32_t offset : GetSetArgument())
   {
      IfcTokenType t = GetTokenType(offset);
      if (t != IfcTokenType::STRING && t != IfcTokenType::LABEL) continue;
      StepBack();
      std::string_view name = GetStringArgument();
      if (maps.contains(name)) name = maps.at(name);
      for (IFC_SCHEMA s : _schemaManager.GetAvailableSchemas())
      {
         if (_schemaManager.GetSchemaName(s) == name) return s;
      }
   }
   return IFC2X3;
}
   
   bool IfcLoader::LoadFile(std::istream &requestData)
   { 
     if (!_tokenStream->SetTokenSource(requestData)) return false;
     ParseLines();
     return true;
   }
   
   void IfcLoader::WriteLine(const IfcLine &line, std::ostream &output, const std::map<uint32_t, std::string> &replacements) const
   {
      _tokenStream->MoveTo(line.tapeOffset);
      bool newLine = true;
      bool insideSet = false;
      IfcTokenType prev = IfcTokenType::EMPTY;
      // where an argument that is replaced goes
      std::optional<std::ostream> discarded;
      std::ostream *out = &output;
      uint32_t depth = 0;
      uint32_t arguments = 0;
      while (!_tokenStream->IsAtEnd())
      {
        IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());

        const bool startsArgument = depth == 1 && t != IfcTokenType::SET_END && prev != IfcTokenType::LABEL;
        if (startsArgument || (depth == 1 && t == IfcTokenType::SET_END)) out = &output;
        if (t == IfcTokenType::SET_BEGIN) depth++;
        if (t == IfcTokenType::SET_END) depth--;

        if (t != IfcTokenType::SET_END && t != IfcTokenType::LINE_END)
        {
          if (insideSet && prev != IfcTokenType::SET_BEGIN && prev != IfcTokenType::LABEL && prev != IfcTokenType::LINE_END)
          {
            *out << ",";
          }
        }

        if (startsArgument)
        {
          const auto replacement = replacements.find(arguments++);
          if (replacement != replacements.end())
          {
            *out << replacement->second;
            if (!discarded) discarded.emplace(nullptr);
            out = &*discarded;
          }
        }

        if (t == IfcTokenType::LINE_END)
        {
          output << ";" << std::endl;
          break;
        }

        switch (t)
        {
          case IfcTokenType::UNKNOWN:
          {
            *out << "*";
            break;
          }
          case IfcTokenType::EMPTY:
          {
            *out << "$";
            break;
          }
          case IfcTokenType::SET_BEGIN:
          {
            *out << "(";
            insideSet = true;
            break;
          }
          case IfcTokenType::SET_END:
          {
            *out << ")";
            break;
          }
          case IfcTokenType::BINARY:
          {
            *out << '\"' << _tokenStream->ReadBinaryString() << '\"';
            break;
          }
          case IfcTokenType::STRING:
          {
            *out << "'";
            *out << _tokenStream->ReadString();
            *out << "'";
            break;
          }
          case IfcTokenType::ENUM:
          {
            *out << "." << _tokenStream->ReadString() << ".";
            break;
          }
          case IfcTokenType::REF:
          {
            *out << "#" << _tokenStream->Read<uint32_t>();
            if (newLine) *out << "=";
            break;
          }
          case IfcTokenType::LABEL:
          case IfcTokenType::REAL:
          case IfcTokenType::INTEGER:
          { 
            *out << _tokenStream->ReadString();
            break;
          }
          default:
            break;
        }

        if (t == IfcTokenType::LINE_END)
        {
          newLine = true;
          insideSet = false;
        }
        else
        {
          newLine = false;
        }
        prev = t;
      }
   }

   std::string IfcLoader::GetLineAsText(const uint32_t expressID, const std::map<uint32_t, std::string> &replacements) const
   {
      std::ostringstream output;
      WriteLine(_lines.at(expressID), output, replacements);
      std::string text = output.str();
      // without the line break
      text.pop_back();
      return text;
   }

   void IfcLoader::SaveFile(const std::function<void(char *, size_t)> &outputData, bool orderLinesByExpressID) const
   { 
      std::ostringstream output;
      output << "ISO-10303-21;"<<std::endl<<"HEADER;"<<std::endl;
      output << "/******************************************************" << std::endl;
      output << "* STEP Physical File produced by: That Open Engine WebIfc " << WEB_IFC_VERSION_NUMBER << std::endl;
      output << "* Module: web-ifc/IfcLoader" << std::endl;
      output << "* Version: " << WEB_IFC_VERSION_NUMBER << std::endl;
      output << "* Source: https://github.com/ThatOpen/engine_web-ifc" << std::endl;
      output << "* Issues: https://github.com/ThatOpen/engine_web-ifc/issues" << std::endl;
      output << "******************************************************/" << std::endl;
      
      uint32_t linesWritten = 0;
      for (uint8_t z=0; z < 2; z++)
      {
        std::vector<IfcLine>* currentLines;
        if(z==0) currentLines= (std::vector<IfcLine>*) &_headerLines;
        else {
          currentLines =  new std::vector<IfcLine>();
          std::transform( _lines.begin(), _lines.end(), std::back_inserter( *currentLines ), [](auto &kv){ return kv.second;}  );
        }
		if (orderLinesByExpressID) {
			// Sort based on tapeOffset, which preserves the order by which the lines have been pushed
			std::sort(currentLines->begin(), currentLines->end(), [](const IfcLine& a, const IfcLine& b) { return a.tapeOffset < b.tapeOffset; });
		}
        for(uint32_t i=0; i < currentLines->size();i++)
        {
       
          IfcLine * line = &(*currentLines)[i];

          if (line->ifcType == 0) continue;
          WriteLine(*line, output);
          linesWritten++;
          if (linesWritten > _lineWriterBuffer ) 
          {
            std::string tmp = output.str();
            outputData((char*)tmp.c_str(),tmp.size());
            output.str("");
            output.clear();
            linesWritten=0;
          }
        }
        if (z==0) output << "ENDSEC;"<<std::endl<<"DATA;"<<std::endl;
      }
      output << "ENDSEC;"<<std::endl<<"END-ISO-10303-21;";
      std::string tmp = output.str();
      outputData((char*)tmp.c_str(),tmp.size());
   }
   
   void IfcLoader::SaveFile(std::ostream &outputData, bool orderLinesByExpressID) const
   { 
     SaveFile([&](char* src, size_t srcSize) {
          outputData.write(src,srcSize);
		 },orderLinesByExpressID);
   }
      
   bool IfcLoader::IsAtEnd() const
   {
     return _tokenStream->IsAtEnd();
   }
  
   void IfcLoader::ParseLines() 
   {
      ++_revision;
  			_lines.reserve(_tokenStream->GetNoLines());
        uint32_t currentIfcType = 0;
  			uint32_t currentExpressID = 0;
  			uint32_t currentTapeOffset = 0;
  			while (!_tokenStream->IsAtEnd())
  			{
          IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());
  				switch (t)
  				{
  				case IfcTokenType::LINE_END:
  				{
            if (currentIfcType !=0)
  					{
  						IfcLine l = IfcLine();
  						l.ifcType = currentIfcType;
  						l.tapeOffset = currentTapeOffset;
  						if(currentIfcType == webifc::schema::FILE_DESCRIPTION || currentIfcType == webifc::schema::FILE_NAME || currentIfcType == webifc::schema::FILE_SCHEMA )
              {
                _headerLines.push_back(l);
              }
              else if (currentExpressID != 0)
              {
                _ifcTypeToExpressID[currentIfcType].push_back(currentExpressID);
                _maxExpressId = std::max(_maxExpressId, currentExpressID);
                _lines[currentExpressID]=l;
                currentExpressID = 0;
              }
              currentIfcType = 0;
  					}
  					currentTapeOffset = _tokenStream->GetReadOffset();
  					break;
  				}
  				case IfcTokenType::UNKNOWN:
  				case IfcTokenType::EMPTY:
  				case IfcTokenType::SET_BEGIN:
  				case IfcTokenType::SET_END:
  					break;
				case IfcTokenType::BINARY:
  				case IfcTokenType::STRING:
          case IfcTokenType::REAL:
          case IfcTokenType::INTEGER:
  				case IfcTokenType::ENUM:
  				{
  					auto size = _tokenStream->ReadLength(t);
            _tokenStream->Forward(size);
  					break;
  				}
  				case IfcTokenType::LABEL:
  				{
  					std::string_view s = _tokenStream->ReadString();
  					if (currentIfcType == 0) currentIfcType = _schemaManager.IfcTypeToTypeCode(s);
  					break;
  				}
  				case IfcTokenType::REF:
  				{
  					uint32_t ref = _tokenStream->Read<uint32_t>();
  					if (currentExpressID == 0) currentExpressID = ref;
  					break;
  				}
  				default:
  					break;
  				}
  			}
   }
   
   uint32_t IfcLoader::GetMaxExpressId() const
   { 
      return _maxExpressId;
   }
   
   bool IfcLoader::IsValidExpressID(const uint32_t expressID) const
   {  
   	 if (expressID == 0 || expressID > _maxExpressId || !_lines.contains(expressID)) return false;
     else return true;
   }
   
   uint32_t IfcLoader::GetLineType(const uint32_t expressID) const
   { 
      if (expressID == 0 || expressID > _maxExpressId) {
        spdlog::error("[GetLineType()] Attempt to Access Invalid ExpressID {}", expressID);
        return 0;
      }

      const auto lineIt = _lines.find(expressID);
      if (lineIt == _lines.end()) {
          spdlog::error("[GetLineType()] Attempt to Access Invalid ExpressID {}", expressID);
          return 0;
      }

      return lineIt->second.ifcType;
   }
   
   IfcLoader::~IfcLoader()
   { 
      delete _tokenStream;
      _lines.clear();
      _headerLines.clear();
   }
   
   void IfcLoader::MoveToLineArgument(const uint32_t expressID, const uint32_t argumentIndex) const
   {
       const auto lineIt = _lines.find(expressID);
       if (lineIt == _lines.end()) return;
       _tokenStream->MoveTo(lineIt->second.tapeOffset);
       ArgumentOffset(argumentIndex);
   }
   
   void IfcLoader::MoveToHeaderLineArgument(const uint32_t lineID, const uint32_t argumentIndex) const
   { 
     _tokenStream->MoveTo(_headerLines[lineID].tapeOffset);
   	 ArgumentOffset(argumentIndex);	
   }
   
   std::string_view IfcLoader::GetStringArgument() const
   { 
   	 _tokenStream->Read<char>(); // string type
     return _tokenStream->ReadString();
   }

   std::string_view IfcLoader::GetBinaryArgument() const
   {
   	 _tokenStream->Read<char>(); // binary type
     return _tokenStream->ReadBinaryString();
   }

   std::string IfcLoader::GetDecodedStringArgument() const
   { 
      std::string_view str = GetStringArgument();
      return p21decode(str);
   }

   void IfcLoader::PushDouble(double input)
   {             
      std::string numberString = std::format("{}", input);
      size_t eLoc = numberString.find_first_of('e');
      if (eLoc != std::string::npos) numberString[eLoc]='E';
      else if (std::floor(input) == input) numberString+='.';
      uint16_t length = numberString.size();
      Push<uint16_t>((uint16_t)length);
      Push((void*)numberString.c_str(), numberString.size());        
   }

   void IfcLoader::PushInt(int64_t input)
   {
    std::string numberString = std::to_string(input);
    uint16_t length = numberString.size();
    Push<uint16_t>((uint16_t)length);
    Push((void*)numberString.c_str(), numberString.size());             
   } 
   
   double IfcLoader::GetDoubleArgument() const
   { 
      std::string_view str = GetStringArgument();
      double number_value = 0;
      fast_float::from_chars(str.data(), str.data() + str.size(), number_value);
      return number_value;
   }

   std::string_view  IfcLoader::GetDoubleArgumentAsString() const
   {
      return GetStringArgument();
   }

   int64_t IfcLoader::GetIntArgument() const
   {
       std::string_view str = GetStringArgument();
       return std::stoll(std::string(str));
   }

  int64_t IfcLoader::GetIntArgument(const uint32_t tapeOffset) const
  {
    _tokenStream->MoveTo(tapeOffset);
    return GetIntArgument();
  }

  uint32_t IfcLoader::GetCurrentLineExpressID() const
  {
      if (_lines.size()==0) return 0;
      uint32_t prevLine = 0;
      uint32_t pos = _tokenStream->GetReadOffset();
      for (const auto & [key, value] : _lines) {
         if (value.tapeOffset > pos) break;
         prevLine = key;
      }
      return prevLine;
  }
   
   uint32_t IfcLoader::GetRefArgument() const
   { 
      if (_tokenStream->Read<char>() != IfcTokenType::REF)
     	{
     		spdlog::error("[GetRefArgument()] unexpected token type, expected REF {}", GetCurrentLineExpressID());
     		return 0;
     	}
     	return _tokenStream->Read<uint32_t>();
   }
   
  uint32_t IfcLoader::GetRefArgument(const uint32_t tapeOffset) const
	{
			_tokenStream->MoveTo(tapeOffset);
			return GetRefArgument();
	}
    
  double IfcLoader::GetDoubleArgument(const uint32_t tapeOffset) const
	{
		_tokenStream->MoveTo(tapeOffset);
		return GetDoubleArgument();
	}

  void IfcLoader::RemoveLine(const uint32_t expressID)
  {
      ++_revision;
      const auto lineIt = _lines.find(expressID);
      if (lineIt == _lines.end()) return;
      std::erase(_ifcTypeToExpressID[lineIt->second.ifcType], expressID);
      _lines.erase(lineIt);
  }
  
  void IfcLoader::UpdateLineTape(const uint32_t expressID, const uint32_t type, const uint32_t start)
  {
      ++_revision;
      const auto lineIt = _lines.find(expressID);
      if (lineIt == _lines.end()) {
        // create line object
  		IfcLine line = IfcLine();
  		// fill line data
  		line.ifcType = type;
        line.tapeOffset = start;
        //place in vector
        _lines[expressID]=line;
  		_ifcTypeToExpressID[type].push_back(expressID);
        _maxExpressId = std::max(expressID, _maxExpressId);
      }
      else {
          _lines[expressID].tapeOffset = start;
      }
  }

  void IfcLoader::AddHeaderLineTape(const uint32_t type, const uint32_t start)
  {
      ++_revision;
    
      IfcLine l = IfcLine();
      l.ifcType = type;
      l.tapeOffset = start;
      _headerLines.push_back(l);
  }
  
  IfcTokenType IfcLoader::GetTokenType(uint32_t tapeOffset) const
  {
    _tokenStream->MoveTo(tapeOffset);
    return GetTokenType();
  }
   
   uint32_t IfcLoader::GetOptionalRefArgument() const
   { 
      IfcTokenType t = GetTokenType();
     	if (t == IfcTokenType::EMPTY)
     	{
     		return 0;
     	}
     	else if (t == IfcTokenType::REF)
     	{
     		return _tokenStream->Read<uint32_t>();
     	}
     	else
     	{
     		spdlog::error("[GetOptionalRefArgument()] unexpected token type, expected REF or EMPTY", GetCurrentLineExpressID());
     		return 0;
     	}
   }
   
   IfcTokenType IfcLoader::GetTokenType() const
   { 
     return static_cast<IfcTokenType>(_tokenStream->Read<char>());
   }

   void IfcLoader::Push(void *v, uint64_t size)
   {
     _tokenStream->Push(v,size);
   }
   
   uint64_t IfcLoader::GetTotalSize()  const
   {
     return _tokenStream->GetTotalSize();
   }
     
   const std::vector<uint32_t> IfcLoader::GetSetArgument() const
   { 
     std::vector<uint32_t> tapeOffsets;
     tapeOffsets.reserve(4);

     // The cursor must be on the SET_BEGIN of the list. Anything else (a reference,
     // an empty list, a line end left behind by a missing line) is not a list.
     if (GetTokenType() != IfcTokenType::SET_BEGIN)
     {
         StepBack();
         spdlog::error("[GetSetArgument()] expected set begin {}", GetCurrentLineExpressID());
         return tapeOffsets;
     }
     int depth = 1;
     while (depth > 0)
     {
         // A list never spans lines and the tape ends with the last line:
         // stop at either, so a malformed list cannot walk past the end of the tape.
         if (_tokenStream->IsAtEnd())
         {
             spdlog::error("[GetSetArgument()] unexpected end of file {}", GetCurrentLineExpressID());
             break;
         }
         uint32_t offset = _tokenStream->GetReadOffset();
         IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());

         switch (t) {
         case IfcTokenType::SET_BEGIN:
             depth++;
             break;
         case IfcTokenType::SET_END:
             depth--;
             break;
         case IfcTokenType::LINE_END:
             StepBack();
             spdlog::error("[GetSetArgument()] unterminated list {}", GetCurrentLineExpressID());
             return tapeOffsets;
         case IfcTokenType::REF:
             tapeOffsets.push_back(offset);
             _tokenStream->Read<uint32_t>();
             break;
         case IfcTokenType::BINARY:
         case IfcTokenType::STRING:
         case IfcTokenType::INTEGER:
         case IfcTokenType::REAL:
         case IfcTokenType::LABEL:
         case IfcTokenType::ENUM: {
             tapeOffsets.push_back(offset);
             size_t length = _tokenStream->ReadLength(t);
             _tokenStream->Forward(length);
             break;
         }
         default:
             spdlog::error("[GetSetArgument[]) unexpected token", GetCurrentLineExpressID());
             break;
         }
     }

     return tapeOffsets;
   }
   
   const std::vector<std::vector<uint32_t>> IfcLoader::GetSetListArgument() const
   { 
     std::vector<std::vector<uint32_t>> tapeOffsets;
   	 // The cursor must be on the SET_BEGIN of the list (see GetSetArgument)
   	 if (GetTokenType() != IfcTokenType::SET_BEGIN)
   	 {
   	 	StepBack();
   	 	spdlog::error("[GetSetListArgument()] expected set begin {}", GetCurrentLineExpressID());
   	 	return tapeOffsets;
   	 }
   	 int depth = 1;
   	 std::vector<uint32_t> tempSet;

     	while (true)
     	{
     		// Bounded by the end of the tape and by the end of the line (see GetSetArgument)
     		if (_tokenStream->IsAtEnd())
     		{
     			spdlog::error("[GetSetListArgument()] unexpected end of file {}", GetCurrentLineExpressID());
     			break;
     		}
     		uint32_t offset = _tokenStream->GetReadOffset();
     		IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());

     		if (t == IfcTokenType::LINE_END)
     		{
     			StepBack();
     			spdlog::error("[GetSetListArgument()] unterminated list {}", GetCurrentLineExpressID());
     			break;
     		}
     		else if (t == IfcTokenType::SET_BEGIN)
     		{
     			tempSet = std::vector<uint32_t>();
     			depth++;
     		}
     		else if (t == IfcTokenType::SET_END)
     		{
     			if (tempSet.size() > 0)
     			{
     				tapeOffsets.push_back(tempSet);
     				tempSet = std::vector<uint32_t>();
     			}
     			depth--;
     		}
     		else
     		{
     			tempSet.push_back(offset);

     			if (t == IfcTokenType::REF)
     			{
     				_tokenStream->Read<uint32_t>();
     			}
			else if (t == IfcTokenType::BINARY || t == IfcTokenType::STRING || t == IfcTokenType::INTEGER || t == IfcTokenType::REAL || t == IfcTokenType::LABEL || t == IfcTokenType::ENUM)
     			{
     				size_t length = _tokenStream->ReadLength(t);
     				_tokenStream->Forward(length);
     			}
     			else
     			{
     				spdlog::error("[GetSetListArgument()] unexpected token", GetCurrentLineExpressID());
     			}
     		}

     		if (depth == 0)
     		{
     			break;
     		}
     	}

     	return tapeOffsets;
   }
    
   void IfcLoader::ArgumentOffset(const uint32_t argumentIndex) const
   {
   	uint32_t movedOver = 0;
   	uint32_t setDepth = 0;
   	while (true)
   	{
   		if (setDepth == 1)
   		{
   			movedOver++;

   			if (movedOver-1 == argumentIndex)
   			{
   				return;
   			}
   		}

   		// The argument does not exist: stop at the end of the tape (see GetSetArgument)
   		if (_tokenStream->IsAtEnd())
   		{
   			spdlog::error("[ArgumentOffset()] unexpected end of file {}", GetCurrentLineExpressID());
   			return;
   		}

   		IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());

   		switch (t)
   		{
   		case IfcTokenType::LINE_END:
   		{
   			// Fewer arguments than requested: do not continue into the next line
   			StepBack();
   			spdlog::error("[ArgumentOffset()] unexpected line end {}", GetCurrentLineExpressID());
   			return;
   		}
   		case IfcTokenType::UNKNOWN:
   		case IfcTokenType::EMPTY:
   			break;
   		case IfcTokenType::SET_BEGIN:
   			setDepth++;
   			break;
   		case IfcTokenType::SET_END:
   			setDepth--;
   			if (setDepth == 0)
   			{
   				return;
   			}
   			break;
		case IfcTokenType::BINARY:
   		case IfcTokenType::STRING:
   		case IfcTokenType::ENUM:
   		case IfcTokenType::LABEL:
      case IfcTokenType::INTEGER:
      case IfcTokenType::REAL:
   		{
   			size_t length = _tokenStream->ReadLength(t);
   			_tokenStream->Forward(length);
   			break;
   		}
   		case IfcTokenType::REF:
   		{
   			_tokenStream->Read<uint32_t>();
   			break;
   		}
   		default:
   			break;
   		}
   	}
   }

   uint32_t IfcLoader::GetNoLineArguments(uint32_t expressID) const
   {
      const auto lineIt = _lines.find(expressID);
      if (lineIt == _lines.end()) return 0;
      _tokenStream->MoveTo(lineIt->second.tapeOffset);
      _tokenStream->Read<char>();
      _tokenStream->Read<uint32_t>();
      _tokenStream->Read<char>();
      uint16_t length = _tokenStream->Read<uint16_t>();
      _tokenStream->Forward(length);
      _tokenStream->Read<char>();
      uint32_t noArguments = 0;

       while (true) {
        if (_tokenStream->IsAtEnd()) return noArguments;
        IfcTokenType t = static_cast<IfcTokenType>(_tokenStream->Read<char>());
        if (t == SET_END || t==LINE_END) return noArguments;
        if (t == UNKNOWN || t==EMPTY) {
          noArguments++;
          continue;
        }
        if (t==SET_BEGIN) {
          StepBack();
          GetSetArgument();
          noArguments++;
		      continue;

        }
        if (t == IfcTokenType::BINARY || t == IfcTokenType::STRING || t == IfcTokenType::INTEGER || t == IfcTokenType::REAL || t == IfcTokenType::LABEL || t == IfcTokenType::ENUM) {
          size_t length = _tokenStream->ReadLength(t);
          _tokenStream->Forward(length);
          noArguments++;
          if (t==IfcTokenType::LABEL) GetSetArgument();
          continue;
        }
        if (t == REF) {
          _tokenStream->Read<uint32_t>();
          noArguments++;
          continue;
        }
      }
      return noArguments;
   }

   
   void IfcLoader::MoveToArgumentOffset(const uint32_t expressID, const uint32_t argumentIndex) const
   {
       const auto lineIt = _lines.find(expressID);
       if (lineIt == _lines.end()) return;

        _tokenStream->MoveTo(lineIt->second.tapeOffset);
   	    ArgumentOffset(argumentIndex);
   }
   
   void IfcLoader::StepBack() const {
     _tokenStream->Back();
   }

    double IfcLoader::GetOptionalDoubleParam(double defaultValue = 0) const
    {
      auto tk = GetTokenType();
      if (tk == IfcTokenType::REAL)
      {
        StepBack();
        return GetDoubleArgument();
      }
      if (tk == IfcTokenType::INTEGER)
      {
        StepBack();
        return GetIntArgument();
      }
      return defaultValue;
    }

    std::vector<uint32_t> IfcLoader::GetAllLines() const {
      std::vector<uint32_t> expressIDs;
      std::transform( _lines.begin(), _lines.end(), std::back_inserter( expressIDs ), [](auto &kv){ return kv.first;}  );
      return expressIDs;
    }

    uint32_t IfcLoader::GetNextExpressID(uint32_t expressId) const {
      uint32_t currentId = expressId+1;
      while(!_lines.contains(currentId)) currentId++;
      return currentId;
    }

    std::string IfcLoader::GetExpandedUUIDArgument() const
    {
      return expandIfcGuid(GetStringArgument());
    }    

    std::string IfcLoader::GenerateUUID() const {
      return compressIfcGuid(generateStringUUID());
    }

    IfcLoader * IfcLoader::Clone() {
      return new IfcLoader(_maxExpressId, _lineWriterBuffer,_schemaManager,  _tokenStream->Clone(), _lines, _headerLines, _ifcTypeToExpressID);
    }

    IfcLoader::IfcLoader(uint32_t maxExpressId,uint32_t lineWriterBuffer, const schema::IfcSchemaManager &schemaManager, IfcTokenStream * tokenStream, ankerl::unordered_dense::map<uint32_t, IfcLine> &lines, std::vector<IfcLine> &headerLines,std::unordered_map<uint32_t, std::vector<uint32_t>> &ifcTypeToExpressID)
      : _maxExpressId(maxExpressId) , _lineWriterBuffer(lineWriterBuffer), _schemaManager(schemaManager), _tokenStream(tokenStream), _lines(lines) , _headerLines(headerLines), _ifcTypeToExpressID(ifcTypeToExpressID)
    {}
    
}
