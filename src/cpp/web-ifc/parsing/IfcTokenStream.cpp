/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
 
#include <vector>
#include <istream>
#include "IfcTokenStream.h"

namespace webifc::parsing
{

  IfcTokenStream::IfcTokenStream(const size_t chunkSize, const uint64_t maxChunks) 
  :  _chunkSize(chunkSize), _maxChunks(maxChunks)
  { 
    _cChunk=nullptr;
    _fileStream=nullptr;
  }

  IfcTokenStream::~IfcTokenStream() 
  {
    for (size_t i=0; i < _chunks.size();i++)  _chunks[i].Clear(true);
    _chunks.clear();
    std::vector<IfcTokenChunk>().swap(_chunks);
    delete _fileStream;
  }

  size_t IfcTokenStream::GetNoLines() {
    if (_fileStream != nullptr) return _fileStream->GetNoLines();
    return 0;
  }

  bool IfcTokenStream::SetTokenSource(const std::function<uint32_t(char *, size_t, size_t)> &requestData, bool fromStream)
  {
      _fileStream = new IfcFileStream(requestData,_chunkSize,fromStream);
      // Size the token chunks to the source when it is smaller than a chunk: tokens take about as many bytes as
      // the text, so the source size plus a quarter, rounded up to CHUNK_ROUNDING, holds a small file in one chunk
      // instead of allocating the full chunk size. Sources of about 0.8 chunk or more keep the configured size.
      // A file whose tokens still exceed this continues in further chunks of the same size, as large files do.
      const size_t fileSize = _fileStream->GetFileSize();
      if (fileSize > 0)
      {
        const size_t wanted = ((fileSize + fileSize / 4 + CHUNK_ROUNDING - 1) / CHUNK_ROUNDING) * CHUNK_ROUNDING;
        _chunkSize = std::min(_chunkSize, wanted);
      }
      size_t tokenOffset=0;
      while (!_fileStream->IsAtEnd())
      {
          checkMemory();
          IfcTokenChunk chunk(_chunkSize,tokenOffset,_fileStream->GetRef(),_fileStream);
          if (chunk.HasParseError())
          {
              chunk.Clear(true);
              _fileStream->Clear();
              return false;
          }
          auto cSize = chunk.TokenSize();
          tokenOffset+=cSize;
          if (cSize > _chunkSize) _chunkSize = cSize;
          _chunks.push_back(chunk);
          _activeChunks++;
      }
      _fileStream->Clear();
      if (_chunks.empty()) return false;
      _cChunk = &_chunks.front();
      return true;
  }

bool IfcTokenStream::SetTokenSource(std::istream &requestData)
{ 
   return SetTokenSource([&](char* dest, size_t sourceOffset, size_t destSize) { requestData.seekg(sourceOffset); requestData.read(dest, destSize); return static_cast<uint32_t>(requestData.gcount());},true);
}
  
  LineScan IfcTokenStream::ScanLines(const std::string_view part, const size_t chunkSize, const LineCallback &onLine)
  {
      // as a stream, since the lines need not be counted first
      IfcFileStream fileStream([part](char *dest, size_t sourceOffset, size_t destSize) -> uint32_t
      {
          return sourceOffset >= part.size() ? 0 : static_cast<uint32_t>(part.copy(dest, destSize, sourceOffset));
      }, chunkSize, true);
      LineTracker lineTracker(onLine);
      LineScan result;
      bool failed = false;
      while (!failed && !fileStream.IsAtEnd())
      {
          IfcTokenChunk chunk(chunkSize, 0, fileStream.GetRef(), &fileStream, &lineTracker);
          failed = chunk.HasParseError();
          chunk.Clear(true);
      }
      result.idTooLarge = lineTracker.HasIdTooLarge();
      result.unterminated = failed && !result.idTooLarge && fileStream.IsAtEnd();
      result.malformed = failed && !result.unterminated;
      result.consumed = lineTracker.GetEnd();
      if (!failed && !lineTracker.IsInLine())
      {
          // only blanks and comments follow the last line, unless a comment starts with the next part
          result.consumed = part.size();
          if (part.ends_with('/')) result.consumed--;
      }
      return result;
  }

  std::string_view IfcTokenStream::ReadString() 
  {
      if (!_cChunk->IsLoaded()) {
        checkMemory();
        _activeChunks++;
      }
      auto length = _cChunk->Read<uint16_t>(_readPtr);
      Forward(2);
      if (length > 0) 
      {
        auto str = _cChunk->ReadString(_readPtr,length);
        Forward(length);
        return str;
      }
      return "";
  }

  std::string_view IfcTokenStream::ReadBinaryString()
  {
      if (!_cChunk->IsLoaded()) {
        checkMemory();
        _activeChunks++;
      }
      auto length = _cChunk->Read<BinaryLength>(_readPtr);
      Forward(sizeof(BinaryLength));
      if (length > 0)
      {
        auto str = _cChunk->ReadString(_readPtr,length);
        Forward(length);
        return str;
      }
      return "";
  }
    
  void IfcTokenStream::MoveTo(const size_t pos)
  {
     for (size_t i = _chunks.size(); i-- > 0;)
      {
        if (_chunks[i].GetTokenRef() <= pos) 
        {
          _currentChunk = i;
          _cChunk = &_chunks[_currentChunk];
          _readPtr = pos - _cChunk->GetTokenRef();
          break;
        }
      }
  }
  
  void IfcTokenStream::checkMemory()
  {
    if (_maxChunks != 0 && _activeChunks == _maxChunks){
      for (uint32_t x = 0; x < _chunks.size(); x++) 
      {
        if (_chunks[x].IsLoaded())
        {
          if (_chunks[x].Clear())
          {
            _activeChunks--;
            break;
          }
        }
      }
    }
  }
  
  void IfcTokenStream::Push(void *v, const size_t size)
  {
      if (_chunks.empty())
      {
        _chunks.emplace_back(_chunkSize,0,0,_fileStream);
        _activeChunks++;
      }
      if ( _chunks.back().TokenSize() + size > _chunks.back().GetMaxSize())
      {
        checkMemory();
        size_t fsRef = 0;
        if (_fileStream !=nullptr) fsRef = _fileStream->GetRef();
        _chunks.emplace_back(_chunkSize,_chunks.back().GetTokenRef() + _chunks.back().TokenSize(),fsRef,_fileStream);
        _activeChunks++;
      }
      _chunks.back().Push(v,size);
  }
  
  size_t IfcTokenStream::GetTotalSize()
  {
    if (_chunks.size()==0) return 0;
    return _chunks.back().TokenSize() + _chunks.back().GetTokenRef();
  }
  
  size_t IfcTokenStream::GetReadOffset() 
  {
      return _cChunk->GetTokenRef() + _readPtr;
  }

  IfcTokenStream * IfcTokenStream::Clone() {
    IfcTokenStream * newStream = new IfcTokenStream(_activeChunks,_maxChunks,_chunks,_fileStream->Clone());
    return newStream;
  }

  IfcTokenStream::IfcTokenStream(size_t activeChunks, uint64_t maxChunks, std::vector<IfcTokenStream::IfcTokenChunk> &chunks,IfcTokenStream::IfcFileStream * fileStream) : _activeChunks(activeChunks), _maxChunks(maxChunks), _chunks(chunks),  _cChunk(&chunks[0]), _fileStream(fileStream)
  {}

}