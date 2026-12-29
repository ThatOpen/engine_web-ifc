/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
 

#include "IfcTokenStream.h"
#include "StepBinary.h"
#include <spdlog/spdlog.h>

namespace webifc::parsing
{
  
  IfcTokenStream::IfcTokenChunk::IfcTokenChunk(const size_t chunkSize, const size_t startRef, const size_t fileStartRef, IfcFileStream *fileStream, LineTracker *lineTracker) :  _startRef(startRef), _fileStartRef(fileStartRef), _chunkSize(chunkSize), _fileStream(fileStream), _lineTracker(lineTracker)
  {
    _chunkData = nullptr;
    _loaded=true;
    _currentSize = 0;
    if (_fileStream!=nullptr) Load();
  }

  bool IfcTokenStream::IfcTokenChunk::Clear(bool force)
  {
    if (_fileStream==nullptr && !force) return false; 
    if (_chunkData!=nullptr) { delete[] _chunkData; _chunkData = nullptr; }
    _loaded=false;
    return true;
  }

  bool IfcTokenStream::IfcTokenChunk::Clear()
  {
    return Clear(false);
  }
  
  std::string_view IfcTokenStream::IfcTokenChunk::ReadString(const size_t ptr,const size_t size) 
  {
  		if (!_loaded) Load();
      return std::string_view((char*)_chunkData+ptr,size);
  }
    
  void IfcTokenStream::IfcTokenChunk::Fail(const char *message)
  {
      _parseFailed = true;
      // a part of a source may well end inside a string: ScanLines reports what is wrong with it
      if (_lineTracker == nullptr) spdlog::error(message);
  }

  void IfcTokenStream::IfcTokenChunk::Load()
  {
      _chunkData = new uint8_t[_chunkSize];
      _loaded=true;
      if (_fileStream->GetRef()!=_fileStartRef) _fileStream->Go(_fileStartRef);
      std::vector<char> temp;
      temp.reserve(50);
      _currentSize = 0;
      while ( !_fileStream->IsAtEnd() && _currentSize < _chunkSize)
      {
        const char c = _fileStream->Get();
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
        { 
          _fileStream->Forward();
          continue;
        }

        if (c == '\'')
        {

          _fileStream->Forward();
          temp.clear();
          // apparently I dont fully understand strings in IFC yet
          // this example from uptown shows that escaping is not used: 'Type G5 - 800kg/m\X2\00B2\X0\';
          // this example from a real model shows that double quotes are used as one quote: 'RPC Tree - Deciduous:Scarlet Oak - 42'':946835'
          // turns out this is just part of ISO 10303-21, thanks ottosson!
          while (true)
          {
            if (_fileStream->IsAtEnd()) { Fail("Unterminated STEP string"); return; }
  
            temp.push_back(_fileStream->Get());
            // if its a quote, maybe its the end of the string
            if (_fileStream->Get() == '\'')
            {
              // ISO 10303-21: \S\c encodes a single character c with high bit set.
              // If c happens to be an apostrophe, it is NOT a string terminator.
              size_t sz = temp.size();
              if (sz >= 4 &&
                  temp[sz - 4] == '\\' &&
                  (temp[sz - 3] == 'S' || temp[sz - 3] == 's') &&
                  temp[sz - 2] == '\\')
              {
                _fileStream->Forward();
                continue;
              }
              // if there's another quote behind it, its not
              _fileStream->Forward();
              if (_fileStream->Get() == '\'')
              {
                // we also bump pos, otherwise we still break next loop...
                temp.push_back(_fileStream->Get());
              }
              else
              {
                _fileStream->Back();
                temp.pop_back();
                break;
              }
            }
             _fileStream->Forward();
          }
          Push<uint8_t>(IfcTokenType::STRING);
          Push<uint16_t>(temp.size());
          if (temp.size() > 0) Push(temp.data(),temp.size());
        } 
        else if (c == '"')
        {
          temp.clear();
          _fileStream->Forward();
          while (!_fileStream->IsAtEnd() && _fileStream->Get() != '"')
          {
            const char digit = _fileStream->Get();
            if (BinaryHexDigit(digit) < 0 || temp.size() == MAX_BINARY_LENGTH)
            {
              Fail("Invalid STEP binary digit or value is too long");
              return;
            }
            temp.push_back(CanonicalBinaryDigit(digit));
            _fileStream->Forward();
          }
          if (_fileStream->IsAtEnd() || !IsValidStepBinary(std::string_view(temp.data(), temp.size())))
          {
            Fail("Invalid or unterminated STEP binary value");
            return;
          }
          Push<uint8_t>(IfcTokenType::BINARY);
          Push<BinaryLength>(static_cast<BinaryLength>(temp.size()));
          Push(temp.data(), temp.size());
        }
        else if (c == '#')
        {
          const size_t offset = _fileStream->GetRef();
          _fileStream->Forward();
          uint32_t num = 0;
          bool tooLarge = false;
          char c = _fileStream->Get();
          while (c >= '0' &&  c <= '9')
          {
            const uint32_t digit = c - '0';
            tooLarge = tooLarge || num > (UINT32_MAX - digit) / 10;
            num = num * 10 + digit;
            _fileStream->Forward();
            c = _fileStream->Get();
          }
          Push<uint8_t>(IfcTokenType::REF);
          Push<uint32_t>(num);
          if (_lineTracker != nullptr)
          {
            if (tooLarge) { _lineTracker->IdTooLarge(); Fail("Express ID exceeds 32 bits"); return; }
            _lineTracker->Ref(num, offset);
          }
          // skip next advance
          continue;
        }
        else if (c == '$') Push<uint8_t>(IfcTokenType::EMPTY);
        else if (c == '*')
        {
          if (_fileStream->Prev() == '/')
          {
            _fileStream->Forward();

            // comment
            while (!_fileStream->IsAtEnd() && !(_fileStream->Prev() == '*' && _fileStream->Get() == '/')) _fileStream->Forward();
            if (_fileStream->IsAtEnd()) { Fail("Unterminated STEP comment"); return; }
  
          }
          else Push<uint8_t>(IfcTokenType::UNKNOWN);
        }
        else if (c == '(') Push<uint8_t>(IfcTokenType::SET_BEGIN);
        else if (c >= '0' && c <= '9')
        {
          temp.clear();
          if (_fileStream->Prev() == '-') temp.push_back('-');
          char c = _fileStream->Get();
          bool isFrac = false;
          while ((c >= '0' && c <= '9') || (c == '.') || c == 'e' || c == 'E' || c == '-'|| c == '+')
          {
            temp.push_back(c);
            if (c=='.' || c == 'E') isFrac = true;
            _fileStream->Forward();
            c = _fileStream->Get();
          }
          if (isFrac) Push<uint8_t>(IfcTokenType::REAL);
          else Push<uint8_t>(IfcTokenType::INTEGER);  
          Push<uint16_t>(temp.size());
          Push(temp.data(), temp.size());

          // skip next advance
          continue;
        }
        else if (c == '.')
        {
          temp.clear();
          _fileStream->Forward();
          char c = _fileStream->Get();
          while ( c != '.')
          {
            if (_fileStream->IsAtEnd()) { Fail("Unterminated STEP enumeration"); return; }
            temp.push_back(c);
            _fileStream->Forward();
            c = _fileStream->Get();
          }

          Push<uint8_t>(IfcTokenType::ENUM);
          Push<uint16_t>(temp.size());
          Push(temp.data(), temp.size());
        }
        else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
        {
          const size_t offset = _fileStream->GetRef();
          temp.clear();
          char c = _fileStream->Get();
          while ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')
          {
            temp.push_back(c);
            _fileStream->Forward();
            c = _fileStream->Get();
          }

          Push<uint8_t>(IfcTokenType::LABEL);
          Push<uint16_t>(temp.size());
          Push(temp.data(), temp.size ());
          if (_lineTracker != nullptr) _lineTracker->Label(std::string_view(temp.data(), temp.size()), offset);

          // skip next advance
          continue;
        }
        else if (c == ')') Push<uint8_t>(IfcTokenType::SET_END);
        else if (c == ';')
        {
          Push<uint8_t>(IfcTokenType::LINE_END);
          if (_lineTracker != nullptr) _lineTracker->End(_fileStream->GetRef() + 1);
        }
        _fileStream->Forward();  
      }
    }
}