/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at
    
        http://www.apache.org/licenses/LICENSE-2.0
    
    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#include <iostream>
#include <string>
#include <fstream>

using namespace std;

bool doIcon(const string& resid, const string& filename );

int main()
{
  string resid, filename, restype, discardable;
  int status = 0;
  cout << "#include <JXPM.h>" << endl;

  cin >> resid >> restype >> discardable >> filename;
  while (!cin.eof()) {
    if (restype == "ICON") {
      if (!doIcon(resid, filename))
        status = 1;
    } else {
      cerr << "Unknown restype (" << restype << " for Resource " << resid << endl;
      status = 1;
    }
    cin >> resid >> restype >> discardable >> filename;
  }
  // A missing image fails the build (it used to be left out silently)
  return status;
}

bool doIcon(const string& resid, const string& filename )
{
  string iconname, line;
  
  ifstream xpmfile(filename.c_str());
  if (!xpmfile.good()) {
    cerr << "Couldn't open " <<'"'<< filename <<'"'<< endl;
    return false;
  }
  cout << "/* From file: " << filename << " */" << endl;
  iconname =  resid.substr(2, resid.length() - 2);
  cout << "static char *" << iconname << "Data[] = {" << endl;
  getline(xpmfile, line);//skip the first two lines
  getline(xpmfile, line);
  getline(xpmfile, line);
  if (line == "{")
    getline(xpmfile, line);
  while (!xpmfile.eof()) {
    cout << line << endl;
    getline(xpmfile, line);
  }
  cout << "JXPM " << iconname << "("<<iconname<<"Data);" << endl << endl;
  return true;
}
